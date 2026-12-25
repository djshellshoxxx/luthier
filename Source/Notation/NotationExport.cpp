#include "NotationExport.h"
#include "../Support/UntrustedText.h"
#include "AsciiTabWriter.h" // FEAT2-TAB
#include "TabFingering.h"  // tab-import-export 8
#include "GuitarProLegacyReader.h"
#include "GuitarProRhythm.h"
#include "TabImportPipeline.h"
#include "../Export/MidiProfiles.h"
#include "../Export/MidiFileWriter.h"

#include <algorithm>
#include <cmath>
#include <functional>   // SPEC-SWEEP NE-4
#include <map>
#include <set>

namespace luthier
{

//==============================================================================
const char* getNotationFormatName (NotationFormat format) noexcept
{
    switch (format)
    {
        case NotationFormat::musicXml:  return "MusicXML";
        case NotationFormat::guitarPro: return "Guitar Pro";
        case NotationFormat::asciiTab:  return "ASCII Tab";
        case NotationFormat::midi:      return "MIDI";
        case NotationFormat::numFormats:
        default:                        return "MusicXML";
    }
}

const char* getNotationFormatExtension (NotationFormat format) noexcept
{
    switch (format)
    {
        case NotationFormat::musicXml:  return ".musicxml";
        case NotationFormat::guitarPro: return ".gp";
        case NotationFormat::asciiTab:  return ".txt";
        case NotationFormat::midi:      return ".mid";
        case NotationFormat::numFormats:
        default:                        return ".musicxml";
    }
}

const char* getNotationFormatLoss (NotationFormat format) noexcept
{
    switch (format)
    {
        case NotationFormat::musicXml:
            return "Whammy events become pitch-bend text directions: MusicXML has "
                   "no native whammy element.";

        case NotationFormat::guitarPro:
            return "No loss for supported techniques.";

        case NotationFormat::asciiTab:
            return "Bend curves flatten to symbolic bends.";

        case NotationFormat::midi:
            return "Technique metadata beyond pitch bend and legato is dropped.";

        case NotationFormat::numFormats:
        default:
            return "";
    }
}

//==============================================================================
namespace
{
    /** XML-escapes a string. Nothing in a score is trusted to be XML-safe: a
        track can be named after a preset, and a preset can be named anything. */
    juce::String escapeXml (const juce::String& text)
    {
        return text.replace ("&", "&amp;")
                   .replace ("<", "&lt;")
                   .replace (">", "&gt;")
                   .replace ("\"", "&quot;")
                   .replace ("'", "&apos;");
    }

    /** Divisions per quarter note: a high number keeps triplets and sixteenths exact in
        integer arithmetic, which is what MusicXML wants. */
    constexpr int kMusicXmlDivisions = 480;

    /** One length in MusicXML: <duration>, what `beforeType` puts after it, and <type>. */
    juce::String writtenLength (const GuitarProLength& length, const juce::String& beforeType)
    {
        juce::String text = "        <duration>" + juce::String (length.ticks * kMusicXmlDivisions / GuitarProRhythm::kTicksPerBeat)
                              + "</duration>\n" + beforeType
                              + "        <type>" + juce::String (length.name).toLowerCase() + "</type>\n";

        for (int dot = 0; dot < length.dots; ++dot)
            text << "        <dot/>\n";

        if (length.triplet)
            text << "        <time-modification><actual-notes>3</actual-notes><normal-notes>2</normal-notes></time-modification>\n";

        return text;
    }

    /** One <note>. `begins`: it is struck here, and says how; otherwise it goes on from
        the note before it. `goesOn`: the next note goes on from this one. */
    void writeMusicXmlNote (juce::String& xml, const ScoreNote& note, const GuitarProLength& length, const juce::String& voiceTag,
                            bool standardStaff, bool chordMember, bool begins, bool goesOn, bool graceTarget)
    {
        juce::String step;
        int alter = 0, octave = 0;

        // The standard staff writes a note an octave higher than it
        // sounds, matching the clef's clef-octave-change above.
        PerformanceScore::getMusicXmlPitch (standardStaff ? note.midiNote + 12 : note.midiNote,
                                            step, alter, octave);

        xml << "      <note>\n";

        // Notes that start together are a chord.
        if (chordMember)
            xml << "        <chord/>\n";

        xml << "        <pitch><step>" << step << "</step>";

        if (alter != 0)
            xml << "<alter>" << alter << "</alter>";

        xml << "<octave>" << octave << "</octave></pitch>\n"
            << writtenLength (length, juce::String (begins ? "" : "        <tie type=\"stop\"/>\n")
                                                + (goesOn ? "        <tie type=\"start\"/>\n" : "") + voiceTag);

        // ---- technical: string, fret, and the techniques ------------------
        // The standard staff has no fret numbers to hang these on, so
        // it skips the whole <technical> group (Task X: distinct from
        // the ASCII/GP tab lane, which is where this detail belongs).
        xml << "        <notations>\n";

        if (! begins) xml << "          <tied type=\"stop\"/>\n";
        if (goesOn)   xml << "          <tied type=\"start\"/>\n";

        // What a note is played with is said once, where it is struck.
        static const std::vector<ScoreTechnique> none;
        const auto& techniques = begins ? note.techniques : none;

        if (! standardStaff)
        {
            xml << "          <technical>\n"
                // MusicXML numbers strings from 1 = the highest, as the
                // score indexes them from 0 = the highest.
                << "            <string>" << (note.stringIndex + 1)
                << "</string>\n"
                << "            <fret>" << note.fret << "</fret>\n";

            for (const auto& technique : techniques)
            {
                switch (technique.type)
                {
                    case ScoreTechnique::Type::bend:
                        xml << "            <bend><bend-alter>"
                            << juce::String (technique.value, 2)
                            << "</bend-alter></bend>\n";
                        break;

                    case ScoreTechnique::Type::bendRelease:
                        xml << "            <bend><bend-alter>"
                            << juce::String (technique.value, 2)
                            << "</bend-alter><release/></bend>\n";
                        break;

                    case ScoreTechnique::Type::preBend:
                        xml << "            <bend><bend-alter>"
                            << juce::String (technique.value, 2)
                            << "</bend-alter><pre-bend/></bend>\n";
                        break;

                    case ScoreTechnique::Type::hammerOn:
                        xml << "            <hammer-on type=\"start\"/>\n";
                        break;

                    case ScoreTechnique::Type::pullOff:
                        xml << "            <pull-off type=\"start\"/>\n";
                        break;

                    case ScoreTechnique::Type::palmMute:
                        xml << "            <other-technical>palm-mute</other-technical>\n";
                        break;

                    case ScoreTechnique::Type::naturalHarmonic:
                        xml << "            <harmonic><natural/></harmonic>\n";
                        break;

                    case ScoreTechnique::Type::artificialHarmonic:
                    case ScoreTechnique::Type::pinchHarmonic:
                    case ScoreTechnique::Type::tapHarmonic:
                        xml << "            <harmonic><artificial/></harmonic>\n";
                        break;

                    case ScoreTechnique::Type::tap:
                        xml << "            <tap/>\n";
                        break;

                    case ScoreTechnique::Type::deadNote:
                        xml << "            <other-technical>dead-note</other-technical>\n";
                        break;

                    // auto-articulation.md 9 (FEAT-ASSIST): pick strokes.
                    case ScoreTechnique::Type::pickStrokeUp:
                        xml << "            <up-bow/>\n";
                        break;

                    case ScoreTechnique::Type::pickStrokeDown:
                        xml << "            <down-bow/>\n";
                        break;

                    default:
                        break;
                }
            }

            xml << "          </technical>\n";
        }

        if (graceTarget)
            xml << "          <slur type=\"stop\"/>\n";   // SPEC-SWEEP NE-9

        for (const auto& technique : techniques)
        {
            switch (technique.type)
            {
                case ScoreTechnique::Type::slideUp:
                case ScoreTechnique::Type::slideDown:
                case ScoreTechnique::Type::slideShift:
                    xml << "          <slide type=\"start\"/>\n";
                    break;

                case ScoreTechnique::Type::slideLegato:
                    xml << "          <glissando type=\"start\"/>\n";
                    break;

                case ScoreTechnique::Type::vibrato:
                    xml << "          <ornaments><wavy-line type=\"start\"/></ornaments>\n";
                    break;

                case ScoreTechnique::Type::trill:
                    xml << "          <ornaments><trill-mark/></ornaments>\n";
                    break;

                case ScoreTechnique::Type::accent:
                    xml << "          <articulations><accent/></articulations>\n";
                    break;

                case ScoreTechnique::Type::staccato:
                    xml << "          <articulations><staccato/></articulations>\n";
                    break;

                case ScoreTechnique::Type::letRing:
                    xml << "          <tied type=\"let-ring\"/>\n";
                    break;

                default:
                    break;
            }
        }

        xml << "        </notations>\n      </note>\n";
    }

    /** The measures of a track that fall inside the requested range. */
    void resolveRange (const PerformanceScore& score, const ScoreTrack& track,
                       const NotationExportOptions& options,
                       int& firstMeasure, int& lastMeasure)
    {
        firstMeasure = 0;
        lastMeasure = (int) track.measures.size() - 1;

        if (options.lengthBeats <= 0.0)
            return;

        const auto& meta = score.getMeta();

        const double beatsPerMeasure = (double) meta.timeSignatureNumerator * 4.0
                                         / (double) juce::jmax (1, meta.timeSignatureDenominator);

        if (beatsPerMeasure <= 0.0)
            return;

        firstMeasure = juce::jlimit (0, lastMeasure, (int) (options.fromBeat / beatsPerMeasure));

        lastMeasure = juce::jlimit (
            firstMeasure, lastMeasure,
            (int) std::ceil ((options.fromBeat + options.lengthBeats) / beatsPerMeasure) - 1);
    }
}

namespace
{
    // Into a checked sibling, so a full disk or a pulled drive leaves the old
    // file alone. CRLF as File::replaceWithText writes it.
    bool replaceWithExportText (const juce::File& destination, const juce::String& text)
    {
        return MidiFileWriter::replaceWith (destination, [&text] (juce::OutputStream& out)
        {
            return out.writeText (text, false, false, "\r\n");
        });
    }
}

//==============================================================================
bool NotationExporter::write (const PerformanceScore& score, NotationFormat format,
                              const juce::File& destination,
                              const NotationExportOptions& options)
{
    lastError.clear();

    if (score.getTotalNoteCount() == 0)
    {
        lastError = "There is nothing captured to export.";
        return false;
    }

    destination.getParentDirectory().createDirectory();

    switch (format)
    {
        case NotationFormat::musicXml:
        {
            const auto xml = renderMusicXml (score, options);

            if (! replaceWithExportText (destination, xml))
            {
                lastError = "Could not write " + destination.getFullPathName();
                return false;
            }

            return true;
        }

        case NotationFormat::asciiTab:
        {
            const auto text = renderAsciiTab (score, options);

            if (! replaceWithExportText (destination, text))
            {
                lastError = "Could not write " + destination.getFullPathName();
                return false;
            }

            return true;
        }

        case NotationFormat::midi:
            if (! writeMidi (score, destination, options))
            {
                if (lastError.isEmpty())
                    lastError = "Could not write the MIDI file.";

                return false;
            }

            return true;

        case NotationFormat::guitarPro:
            return writeGuitarPro (score, destination, options);

        case NotationFormat::numFormats:
        default:
            lastError = "Unknown format.";
            return false;
    }
}

//==============================================================================
juce::String NotationExporter::renderMusicXml (const PerformanceScore& score,
                                               const NotationExportOptions& options) const
{
    const auto& meta = score.getMeta();
    const auto& track = score.getTrack (0);

    // Task X (notation-export.md 2.1): a standard staff, no tab, for the
    // reader who does not read fret numbers - decided once, used both in the
    // attributes block below and per note.
    const bool standardStaff = options.staffMode == NotationExportOptions::StaffMode::standardStaff;

    int firstMeasure = 0, lastMeasure = 0;
    resolveRange (score, track, options, firstMeasure, lastMeasure);

    juce::String xml;
    xml.preallocateBytes (16384);

    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<!DOCTYPE score-partwise PUBLIC \"-//Recordare//DTD MusicXML 4.0 Partwise//EN\" "
           "\"http://www.musicxml.org/dtds/partwise.dtd\">\n"
        << "<score-partwise version=\"4.0\">\n"
        << "  <work><work-title>" << escapeXml (meta.title) << "</work-title></work>\n"
        << "  <identification>\n"
        << "    <creator type=\"composer\">" << escapeXml (meta.artist) << "</creator>\n"
        << "    <encoding><software>Luthier</software></encoding>\n"
        << "  </identification>\n"
        << "  <part-list>\n"
        << "    <score-part id=\"P1\"><part-name>" << escapeXml (track.name)
        << "</part-name></score-part>\n"
        << "  </part-list>\n"
        << "  <part id=\"P1\">\n";

    /*  Laid out as Guitar Pro's bars are: every voice fills its bar exactly, whatever
        rings over the next note or the bar line. MusicXML has no positions either, so
        a bar that holds too much moves every note after it. */
    const auto bars = GuitarProRhythm::plan (track, firstMeasure, lastMeasure);

    for (int measureIndex = firstMeasure; measureIndex <= lastMeasure; ++measureIndex)
    {
        if (! juce::isPositiveAndBelow (measureIndex, (int) track.measures.size()))
            break;

        const auto& measure = track.measures[(size_t) measureIndex];

        xml << "    <measure number=\"" << (measureIndex - firstMeasure + 1) << "\">\n";

        if (measureIndex == firstMeasure)
        {
            xml << "      <attributes>\n"
                << "        <divisions>" << kMusicXmlDivisions << "</divisions>\n"
                << "        <key><fifths>0</fifths></key>\n"
                << "        <time><beats>" << measure.timeSignatureNumerator
                << "</beats><beat-type>" << measure.timeSignatureDenominator
                << "</beat-type></time>\n";

            if (standardStaff)
            {
                // Guitar standard notation is treble clef sounding an octave
                // below what is printed - clef-octave-change - or a written
                // middle C would sit in the guitar's low-string territory.
                // Real staff notation, no tab: no staff-details/tuning, that
                // block exists to make fret numbers meaningful and there are
                // none here.
                xml << "        <clef><sign>G</sign><line>2</line>"
                       "<clef-octave-change>-1</clef-octave-change></clef>\n";
            }
            else
            {
                xml << "        <clef><sign>TAB</sign><line>5</line></clef>\n"
                    << "        <staff-details>\n"
                    << "          <staff-lines>" << track.numStrings << "</staff-lines>\n";

                // notation-export 2.1: the tuning is part of the staff, or the frets
                // mean nothing on reimport.
                for (int s = 0; s < track.numStrings; ++s)
                {
                    juce::String step;
                    int alter = 0, octave = 0;

                    // MusicXML numbers strings from the lowest, the opposite of the
                    // score's own convention, so the tuning is written in reverse.
                    const int scoreString = track.numStrings - 1 - s;

                    PerformanceScore::getMusicXmlPitch (track.tuning[(size_t) scoreString],
                                                        step, alter, octave);

                    xml << "          <staff-tuning line=\"" << (s + 1) << "\">"
                        << "<tuning-step>" << step << "</tuning-step>";

                    if (alter != 0)
                        xml << "<tuning-alter>" << alter << "</tuning-alter>";

                    xml << "<tuning-octave>" << octave << "</tuning-octave></staff-tuning>\n";
                }

                if (track.capoFret > 0)
                    xml << "          <capo>" << track.capoFret << "</capo>\n";

                xml << "        </staff-details>\n";
            }

            xml << "      </attributes>\n"
                << "      <direction placement=\"above\">\n"
                << "        <direction-type><metronome><beat-unit>quarter</beat-unit>"
                << "<per-minute>" << juce::String (meta.tempoBpm, 1)
                << "</per-minute></metronome></direction-type>\n"
                << "        <sound tempo=\"" << juce::String (meta.tempoBpm, 1) << "\"/>\n"
                << "      </direction>\n";
        }

        // ---- chord symbols ---------------------------------------------------------
        if (options.chordSymbols)
        {
            for (const auto& [beat, symbol] : measure.chordSymbols)
            {
                int rootAlter = 0;
                juce::String rootStep = symbol.substring (0, 1);

                if (symbol.length() > 1 && symbol[1] == '#')
                    rootAlter = 1;
                else if (symbol.length() > 1 && symbol[1] == 'b')
                    rootAlter = -1;

                xml << "      <harmony>\n"
                    << "        <root><root-step>" << escapeXml (rootStep) << "</root-step>";

                if (rootAlter != 0)
                    xml << "<root-alter>" << rootAlter << "</root-alter>";

                xml << "</root>\n"
                    << "        <kind text=\"" << escapeXml (symbol) << "\">other</kind>\n";

                if (const int offset = juce::roundToInt (beat * kMusicXmlDivisions); offset > 0)
                    xml << "        <offset>" << offset << "</offset>\n";

                xml << "      </harmony>\n";
            }
        }

        // ---- notes -------------------------------------------------------------------
        const auto& bar = bars[(size_t) (measureIndex - firstMeasure)];
        bool voiceWritten = false;

        for (size_t voiceIndex = 0; voiceIndex < bar.voices.size(); ++voiceIndex)
        {
            const auto& voice = bar.voices[voiceIndex];

            if (voice.empty() && voiceIndex > 0)
                continue;

            if (voiceWritten)   // the next voice restarts at the top of the measure
                xml << "      <backup><duration>" << (bar.ticks * kMusicXmlDivisions / GuitarProRhythm::kTicksPerBeat)
                    << "</duration></backup>\n";

            voiceWritten = true;
            const juce::String voiceTag = "        <voice>" + juce::String ((int) voiceIndex + 1) + "</voice>\n";
            int position = 0;

            const auto restUntil = [&] (int tick)
            {
                for (const auto& length : GuitarProRhythm::split (tick - position))
                    xml << "      <note>\n        <rest/>\n" << writtenLength (length, voiceTag) << "      </note>\n";

                position = juce::jmax (position, tick);
            };

            /*  SPEC-SWEEP NE-9 (notation-export 2.1): a very short note that a
                hammer-on or pull-off on the same string follows straight away
                is an ornament - written as a grace note slurred to its target,
                which takes the grace's time. */
            const auto isGrace = [&voice] (size_t i)
            {
                const auto& struck = voice[i];
                const auto& n = *struck.notes.front();

                if (i + 1 >= voice.size() || struck.notes.size() != 1 || struck.tiedIn || struck.tiedOut || n.durationBeats >= 0.25 - 1.0e-6)
                    return false;

                const auto& next = *voice[i + 1].notes.front();
                return next.stringIndex == n.stringIndex
                       && std::abs (next.startBeat - (n.startBeat + n.durationBeats)) < 1.0e-6
                       && (next.hasTechnique (ScoreTechnique::Type::hammerOn)
                             || next.hasTechnique (ScoreTechnique::Type::pullOff));
            };

            bool graceTarget = false;   // the grace before this note left it its time

            for (size_t beatIndex = 0; beatIndex < voice.size(); ++beatIndex)
            {
                const auto& struck = voice[beatIndex];

                if (! graceTarget)
                    restUntil (struck.start);

                if (isGrace (beatIndex))
                {
                    const auto& ornament = *struck.notes.front();
                    juce::String graceStep;
                    int graceAlter = 0, graceOctave = 0;
                    PerformanceScore::getMusicXmlPitch (standardStaff ? ornament.midiNote + 12 : ornament.midiNote,
                                                        graceStep, graceAlter, graceOctave);

                    xml << "      <note>\n        <grace slash=\"yes\"/>\n"
                        << "        <pitch><step>" << graceStep << "</step>";

                    if (graceAlter != 0)
                        xml << "<alter>" << graceAlter << "</alter>";

                    xml << "<octave>" << graceOctave << "</octave></pitch>\n"
                        << voiceTag
                        << "        <type>16th</type>\n"
                        << "        <notations>\n";

                    if (! standardStaff)
                        xml << "          <technical>\n"
                            << "            <string>" << (ornament.stringIndex + 1) << "</string>\n"
                            << "            <fret>" << ornament.fret << "</fret>\n"
                            << "          </technical>\n";

                    xml << "          <slur type=\"start\"/>\n"
                        << "        </notations>\n      </note>\n";

                    graceTarget = true;   // `position` stays: the target starts where the grace did
                    continue;
                }

                /*  notation-export 2.1: MusicXML has no whammy element, so a
                    whammy event is written as a text direction. That is the
                    documented round-trip loss for this format - the information
                    survives for a human reader, not for a parser. */
                if (! struck.tiedIn)
                    for (const auto* note : struck.notes)
                        if (const auto* whammy = note->findTechnique (ScoreTechnique::Type::whammy))
                            xml << "      <direction placement=\"below\"><direction-type><words>"
                                << "whammy " << juce::String (whammy->value, 2) << " st"
                                << "</words></direction-type></direction>\n";

                const auto lengths = GuitarProRhythm::split (struck.end - position);
                position = struck.end;

                for (size_t piece = 0; piece < lengths.size(); ++piece)
                    for (size_t noteIndex = 0; noteIndex < struck.notes.size(); ++noteIndex)
                        writeMusicXmlNote (xml, *struck.notes[noteIndex], lengths[piece], voiceTag, standardStaff, noteIndex > 0,
                                           piece == 0 && ! struck.tiedIn, piece + 1 < lengths.size() || struck.tiedOut,
                                           graceTarget && piece == 0);

                graceTarget = false;
            }

            restUntil (bar.ticks);
        }

        xml << "    </measure>\n";
    }

    xml << "  </part>\n</score-partwise>\n";

    return xml;
}

//==============================================================================
juce::String NotationExporter::renderAsciiTabWindow (const PerformanceScore& score,
                                                     int firstMeasure, int numMeasures,
                                                     const NotationExportOptions& options) const
{
    // FEAT2-TAB: one layout for live view, preview and file export.
    if (score.getNumTracks() == 0) return {};
    return AsciiTabWriter::renderWindow (score.getTrack (0), firstMeasure, numMeasures, options);
}

juce::String NotationExporter::renderAsciiTabWindow (const PerformanceScore& score,
                                                     int firstMeasure, int numMeasures,
                                                     const NotationExportOptions& options,
                                                     std::vector<TabColumnMark>& marks) const
{
    marks.clear();
    if (score.getNumTracks() == 0) return {};
    return AsciiTabWriter::renderWindow (score.getTrack (0), firstMeasure, numMeasures, options, &marks);
}

juce::String NotationExporter::renderAsciiTab (const PerformanceScore& score,
                                               const NotationExportOptions& options) const
{
    // FEAT2-TAB: reuse the captured score, including its per-note techniques.
    return AsciiTabWriter::render (score, options);
}

//==============================================================================
bool NotationExporter::writeMidi (const PerformanceScore& score, const juce::File& destination,
                                  const NotationExportOptions& options) const
{
    const auto& meta = score.getMeta();
    const auto& track = score.getTrack (0);

    int firstMeasure = 0, lastMeasure = 0;
    resolveRange (score, track, options, firstMeasure, lastMeasure);

    constexpr int ticksPerQuarter = 960;

    juce::MidiFile file;
    file.setTicksPerQuarterNote (ticksPerQuarter);

    // ---- tempo and time signature track -------------------------------------------
    {
        juce::MidiMessageSequence meta0;

        meta0.addEvent (juce::MidiMessage::tempoMetaEvent (
            (int) (60000000.0 / juce::jmax (1.0, meta.tempoBpm))), 0.0);

        meta0.addEvent (juce::MidiMessage::timeSignatureMetaEvent (
            meta.timeSignatureNumerator, meta.timeSignatureDenominator), 0.0);

        meta0.addEvent (juce::MidiMessage::textMetaEvent (3, meta.title), 0.0);

        file.addTrack (meta0);
    }

    const double beatsPerMeasure = (double) meta.timeSignatureNumerator * 4.0
                                     / (double) juce::jmax (1, meta.timeSignatureDenominator);

    /*  notation-export 2.4: one track per string, up to sixteen.

        That is what makes the export a guitar part rather than a piano part: a
        DAW that shows one track per string shows the fingering, and a re-import
        knows which string each note was on without guessing. */
    const int numStrings = juce::jlimit (1, 16, track.numStrings);

    for (int stringIndex = 0; stringIndex < numStrings; ++stringIndex)
    {
        juce::MidiMessageSequence sequence;

        const int channel = juce::jlimit (1, 16, stringIndex + 1);

        sequence.addEvent (juce::MidiMessage::textMetaEvent (
            3, "String " + juce::String (stringIndex + 1) + " ("
                 + PerformanceScore::getNoteName (track.tuning[(size_t) stringIndex]) + ")"), 0.0);

        // Guitar Pro reads string and fret from RPN messages, so they go out
        // ahead of the notes.
        sequence.addEvent (juce::MidiMessage::controllerEvent (channel, 101, 0), 0.0);
        sequence.addEvent (juce::MidiMessage::controllerEvent (channel, 100, 0), 0.0);
        sequence.addEvent (juce::MidiMessage::controllerEvent (channel, 6, 2), 0.0);

        bool wroteAnything = false;

        for (int measureIndex = firstMeasure; measureIndex <= lastMeasure; ++measureIndex)
        {
            if (! juce::isPositiveAndBelow (measureIndex, (int) track.measures.size()))
                break;

            const auto& measure = track.measures[(size_t) measureIndex];
            const double measureStart = (double) (measureIndex - firstMeasure) * beatsPerMeasure;

            for (const auto* note : measure.collectNotes())
            {
                if (note->stringIndex != stringIndex)
                    continue;

                // Whole ticks here, as the file has: a hair of a tick between the end of a
                // note and the same note struck again filed the end after the start.
                const double startTicks = std::round ((measureStart + note->startBeat) * ticksPerQuarter);
                const double endTicks = juce::jmax (startTicks + 1.0,
                                                    std::round ((measureStart + note->startBeat + note->durationBeats) * ticksPerQuarter));

                // CC 68 is legato, which is how a hammer-on or pull-off survives
                // into a MIDI file at all.
                const bool legato = note->hasTechnique (ScoreTechnique::Type::hammerOn)
                                      || note->hasTechnique (ScoreTechnique::Type::pullOff);

                // At the note-on's own tick, as MidiPerformance does: a tick
                // earlier put it before the previous legato note's CC 68 off
                // (at that note's end, which is this start), so in 5h7p5 the
                // third note's legato was switched off before it and re-plucked.
                // Added later, it lands after that off at the same tick.
                if (legato)
                    sequence.addEvent (juce::MidiMessage::controllerEvent (channel, 68, 127),
                                       startTicks);

                sequence.addEvent (juce::MidiMessage::noteOn (
                    channel, note->midiNote,
                    (juce::uint8) juce::jlimit (1, 127, (int) (note->velocity * 127.0))),
                    startTicks);

                // Bends and whammy both become pitch bend, which is all MIDI has.
                // tab-import-export 8.3: so do slides (a glide over the last
                // quarter of the note, or into it) and vibrato (a sine), within
                // the two-semitone range the RPN declared.
                const auto wheelFor = [] (double semitones)
                {
                    return juce::jlimit (0, 16383, 8192 + (int) (juce::jlimit (-2.0, 2.0, semitones) / 2.0 * 8192.0));
                };

                for (const auto& technique : note->techniques)
                {
                    using T = ScoreTechnique::Type;
                    const bool isBend = technique.type == T::bend || technique.type == T::whammy
                                          || technique.type == T::preBend || technique.type == T::bendRelease;

                    if (technique.type == T::slideLegato || technique.type == T::slideShift
                         || technique.type == T::slideUp || technique.type == T::slideOut)
                    {
                        const double target = technique.value > 0.0 ? technique.value
                                            : (technique.type == T::slideOut ? note->fret - 5.0 : note->fret + 5.0);
                        const double semis = target - (double) note->fret;
                        const double from = startTicks + 0.75 * note->durationBeats * ticksPerQuarter;

                        for (int k = 0; k <= 4; ++k)
                            sequence.addEvent (juce::MidiMessage::pitchWheel (channel, wheelFor (semis * k / 4.0)),
                                               from + (endTicks - from) * k / 4.0);

                        sequence.addEvent (juce::MidiMessage::pitchWheel (channel, 8192), endTicks);
                        continue;
                    }

                    if (technique.type == T::slideIn)
                    {
                        const double origin = technique.value > 0.0 ? technique.value : juce::jmax (0.0, note->fret - 3.0);
                        const double semis = origin - (double) note->fret;
                        const double to = startTicks + 0.25 * note->durationBeats * ticksPerQuarter;

                        for (int k = 0; k <= 4; ++k)
                            sequence.addEvent (juce::MidiMessage::pitchWheel (channel, wheelFor (semis * (4 - k) / 4.0)),
                                               startTicks + (to - startTicks) * k / 4.0);
                        continue;
                    }

                    if (technique.type == T::vibrato)
                    {
                        const double rateHz = technique.value > 0.0 ? technique.value : 5.5;
                        const double depthSemis = (technique.secondValue > 0.0 ? technique.secondValue : 30.0) / 100.0;
                        const double ticksPerSecond = ticksPerQuarter * juce::jmax (1.0, meta.tempoBpm) / 60.0;
                        const double step = ticksPerSecond / (rateHz * 8.0);
                        const double from = startTicks + 0.25 * note->durationBeats * ticksPerQuarter;

                        int k = 0;
                        for (double at = from; at < endTicks && k < 192; at += step, ++k)
                            sequence.addEvent (juce::MidiMessage::pitchWheel (
                                channel, wheelFor (depthSemis * std::sin (juce::MathConstants<double>::twoPi * k / 8.0))), at);

                        sequence.addEvent (juce::MidiMessage::pitchWheel (channel, 8192), endTicks);
                        continue;
                    }

                    if (! isBend)
                        continue;

                    if (! technique.curve.empty())
                    {
                        for (const auto& [position, semitones] : technique.curve)
                        {
                            const double at = startTicks
                                                + position * note->durationBeats * ticksPerQuarter;

                            // A bend range of two semitones is what the RPN above
                            // declared, so the wheel is scaled to match.
                            const int wheel = juce::jlimit (0, 16383,
                                8192 + (int) (semitones / 2.0 * 8192.0));

                            sequence.addEvent (juce::MidiMessage::pitchWheel (channel, wheel), at);
                        }
                    }
                    else
                    {
                        const int wheel = juce::jlimit (0, 16383,
                            8192 + (int) (technique.value / 2.0 * 8192.0));

                        sequence.addEvent (juce::MidiMessage::pitchWheel (channel, wheel),
                                           startTicks + 1.0);
                    }

                    // And back to centre, or the next note on this string inherits
                    // the bend.
                    sequence.addEvent (juce::MidiMessage::pitchWheel (channel, 8192), endTicks);
                }

                sequence.addEvent (juce::MidiMessage::noteOff (channel, note->midiNote), endTicks);

                if (legato)
                    sequence.addEvent (juce::MidiMessage::controllerEvent (channel, 68, 0), endTicks);

                wroteAnything = true;
            }
        }

        if (wroteAnything)
        {
            sequence.updateMatchedPairs();
            file.addTrack (sequence);
        }
    }

    if (! MidiFileWriter::write (destination, file))
    {
        lastError = "Could not write " + destination.getFullPathName();
        return false;
    }

    return true;
}

//==============================================================================
namespace
{
    /*  Guitar Pro 7's marks. The numbers and the places they stand in are the format's
        own: let ring, accents, vibrato, trills and ghost notes belong to the note, and
        pick strokes, slaps, pops and the bar to the beat. As note properties, which is
        where they were written, Guitar Pro passes over them. */
    enum GpifSlide { gpShift = 1, gpLegato = 2, gpOutDown = 4, gpOutUp = 8, gpInFromBelow = 16, gpInFromAbove = 32 };
    enum GpifAccent { gpStaccato = 1, gpAccent = 8 };

    void writeGpifBeatProperties (juce::String& xml, const std::vector<const ScoreNote*>& notes)
    {
        using Type = ScoreTechnique::Type;
        juce::String properties;

        const auto any = [&notes] (Type type)
        {
            for (const auto* n : notes)
                if (const auto* found = n->findTechnique (type))
                    return found;

            return (const ScoreTechnique*) nullptr;
        };

        if (any (Type::pickStrokeUp) != nullptr)
            properties << "        <Property name=\"PickStroke\"><Direction>Up</Direction></Property>\n";
        else if (any (Type::pickStrokeDown) != nullptr)
            properties << "        <Property name=\"PickStroke\"><Direction>Down</Direction></Property>\n";

        if (any (Type::slap) != nullptr)
            properties << "        <Property name=\"Slapped\"><Enable/></Property>\n";

        if (any (Type::pop) != nullptr)
            properties << "        <Property name=\"Popped\"><Enable/></Property>\n";

        // SPEC-SWEEP NE-12: the bar, with its curve's first, middle and last points
        // (100 = a whole tone).
        if (const auto* whammy = any (Type::whammy))
        {
            const auto valueAt = [whammy] (size_t index)
            {
                return whammy->curve.empty() ? whammy->value
                                             : whammy->curve[juce::jmin (index, whammy->curve.size() - 1)].second;
            };

            const auto middle = whammy->curve.empty() ? (size_t) 0 : whammy->curve.size() / 2;
            const auto last = whammy->curve.empty() ? (size_t) 0 : whammy->curve.size() - 1;

            properties << "        <Property name=\"WhammyBar\"><Enable/></Property>\n"
                       << "        <Property name=\"WhammyBarOriginValue\"><Float>" << juce::String (valueAt (0) * 50.0, 2) << "</Float></Property>\n"
                       << "        <Property name=\"WhammyBarMiddleValue\"><Float>" << juce::String (valueAt (middle) * 50.0, 2) << "</Float></Property>\n"
                       << "        <Property name=\"WhammyBarDestinationValue\"><Float>" << juce::String (valueAt (last) * 50.0, 2) << "</Float></Property>\n";
        }

        if (properties.isNotEmpty())
            xml << "      <Properties>\n" << properties << "      </Properties>\n";
    }

    /** One <Note>. A note written as several tied ones is struck by the first of them
        (`begins`) and left by the last (`ends`). */
    void writeGpifNote (juce::String& xml, int id, const ScoreNote& note, const ScoreTrack& track,
                        bool begins, bool ends, bool legatoOrigin)
    {
        using Type = ScoreTechnique::Type;
        juce::String properties, marks;
        int slides = 0, accents = 0;

        const auto enable = [&properties] (const char* name)
        {
            properties << "        <Property name=\"" << name << "\"><Enable/></Property>\n";
        };

        const auto number = [&properties] (const char* name, double value)
        {
            properties << "        <Property name=\"" << name << "\"><Float>" << juce::String (value, 2) << "</Float></Property>\n";
        };

        const auto harmonic = [&properties] (const char* type)
        {
            properties << "        <Property name=\"HarmonicType\"><HType>" << type << "</HType></Property>\n";
        };

        for (const auto& technique : note.techniques)
        {
            if (ends)
                switch (technique.type)
                {
                    case Type::slideShift:  slides |= gpShift; break;
                    case Type::slideLegato: slides |= gpLegato; break;
                    case Type::slideUp:     slides |= gpOutUp; break;
                    case Type::slideDown:   slides |= gpOutDown; break;
                    case Type::slideOut:    slides |= technique.value > note.fret ? gpOutUp : gpOutDown; break;
                    default: break;
                }

            if (! begins)
                continue;

            // notation-export 2.2 promises full technique fidelity here.
            switch (technique.type)
            {
                case Type::bend:
                case Type::bendRelease:
                case Type::preBend:
                {
                    const double full = technique.value * 50.0;
                    enable ("Bended");
                    number ("BendOriginValue", technique.type == Type::preBend ? full : 0.0);
                    number ("BendMiddleValue", technique.type == Type::bend ? full * 0.5 : full);
                    number ("BendDestinationValue", technique.type == Type::bendRelease ? 0.0 : full);
                    break;
                }

                case Type::slideIn:            slides |= technique.value > note.fret ? gpInFromAbove : gpInFromBelow; break;
                case Type::hammerOn:
                case Type::pullOff:            enable ("HopoDestination"); break;
                case Type::palmMute:           enable ("PalmMuted"); break;
                case Type::deadNote:           enable ("Muted"); break;
                case Type::tap:                enable ("Tapped"); break;
                case Type::naturalHarmonic:    harmonic ("Natural"); break;
                case Type::pinchHarmonic:      harmonic ("Pinch"); break;
                case Type::artificialHarmonic: harmonic ("Artificial"); break;
                case Type::tapHarmonic:        harmonic ("Tap"); break;
                case Type::vibrato:            marks << "      <Vibrato>Slight</Vibrato>\n"; break;
                // Guitar Pro 7 marks the note; the property is what this wrote before.
                case Type::letRing:            marks << "      <LetRing/>\n"; enable ("LetRing"); break;
                case Type::ghostNote:          marks << "      <AntiAccent>Normal</AntiAccent>\n"; break;
                case Type::accent:             accents |= gpAccent; break;
                case Type::staccato:           accents |= gpStaccato; break;

                case Type::trill:
                {
                    // The other note's pitch, counted without the capo as the tuning is.
                    const int open = track.tuning[(size_t) juce::jlimit (0, kMaxStrings - 1, note.stringIndex)];
                    marks << "      <Trill>" << juce::jlimit (0, 127, open + (technique.value > 0.0 ? juce::roundToInt (technique.value) : note.fret + 2)) << "</Trill>\n";
                    break;
                }

                default: break;   // the beat's, or a slide out, above
            }
        }

        if (ends && legatoOrigin)
            enable ("HopoOrigin");

        if (slides != 0)
            properties << "        <Property name=\"Slide\"><Flags>" << slides << "</Flags></Property>\n";

        if (accents != 0)
            marks << "      <Accent>" << accents << "</Accent>\n";

        if (! begins || ! ends)
            marks << "      <Tie origin=\"" << (ends ? "false" : "true") << "\" destination=\"" << (begins ? "false" : "true") << "\"/>\n";

        xml << "    <Note id=\"" << id << "\">\n" << marks
            << "      <Properties>\n"
            << "        <Property name=\"String\"><String>" << (track.numStrings - 1 - note.stringIndex) << "</String></Property>\n"
            << "        <Property name=\"Fret\"><Fret>" << note.fret << "</Fret></Property>\n"
            << properties
            << "      </Properties>\n"
            << "    </Note>\n";
    }
}

juce::String NotationExporter::renderGuitarProXml (const PerformanceScore& score,
                                                   const NotationExportOptions& options) const
{
    const auto& meta = score.getMeta();
    const auto& track = score.getTrack (0);

    int firstMeasure = 0, lastMeasure = 0;
    resolveRange (score, track, options, firstMeasure, lastMeasure);

    juce::String xml;
    xml.preallocateBytes (16384);

    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<GPIF>\n"
        << "  <GPVersion>7</GPVersion>\n"
        << "  <Score>\n"
        << "    <Title>" << escapeXml (meta.title) << "</Title>\n"
        << "    <Artist>" << escapeXml (meta.artist) << "</Artist>\n"
        << "    <Tempo>" << juce::String (meta.tempoBpm, 1) << "</Tempo>\n"
        << "  </Score>\n"
        // Guitar Pro takes the tempo and the order of the tracks from here.
        << "  <MasterTrack>\n"
        << "    <Tracks>0</Tracks>\n"
        << "    <Automations>\n"
        << "      <Automation><Type>Tempo</Type><Linear>false</Linear><Bar>0</Bar><Position>0</Position>"
        << "<Visible>true</Visible><Value>" << juce::String (meta.tempoBpm, 1) << " 2</Value></Automation>\n"
        << "    </Automations>\n"
        << "  </MasterTrack>\n"
        << "  <Tracks>\n"
        << "    <Track id=\"0\">\n"
        << "      <Name>" << escapeXml (track.name) << "</Name>\n"
        << "      <Staves>\n"
        << "        <Staff>\n"
        << "          <Properties>\n"
        << "            <Property name=\"Tuning\"><Pitches>";

    // GPIF lists the tuning from the lowest string upward.
    for (int s = track.numStrings - 1; s >= 0; --s)
        xml << track.tuning[(size_t) s] << (s > 0 ? " " : "");

    xml << "</Pitches></Property>\n";

    if (track.capoFret > 0)
        xml << "            <Property name=\"CapoFret\"><Fret>" << track.capoFret
            << "</Fret></Property>\n";

    /*  SPEC-SWEEP NE-13 (notation-export 2.2): real chord diagrams. Each chord's
        diagram is the voicing played where it first occurs - the string and
        fret of every note starting within half a beat of the symbol. */
    juce::StringArray chordNames;
    juce::String diagramsXml;

    if (options.chordDiagrams)
    {
        for (int m = firstMeasure; m <= lastMeasure && juce::isPositiveAndBelow (m, (int) track.measures.size()); ++m)
        {
            const auto& measure = track.measures[(size_t) m];

            for (const auto& [beat, symbol] : measure.chordSymbols)
            {
                if (chordNames.contains (symbol))
                    continue;

                std::vector<std::pair<int, int>> frets;   // (GPIF string, fret)
                int lowest = 99;

                for (const auto* note : measure.collectNotes())
                    if (note->startBeat >= beat - 1.0e-6 && note->startBeat < beat + 0.5)
                    {
                        frets.emplace_back (track.numStrings - 1 - note->stringIndex, note->fret);

                        if (note->fret > 0)
                            lowest = juce::jmin (lowest, note->fret);
                    }

                const int baseFret = (lowest == 99 || lowest <= 3) ? 0 : lowest - 1;

                diagramsXml << "              <Item id=\"" << chordNames.size() << "\" name=\"" << escapeXml (symbol) << "\">\n"
                            << "                <Diagram stringCount=\"" << track.numStrings
                            << "\" fretCount=\"5\" baseFret=\"" << baseFret << "\">\n";

                for (const auto& [string, fret] : frets)
                    diagramsXml << "                  <Fret string=\"" << string << "\" fret=\"" << (fret - baseFret) << "\"/>\n";

                diagramsXml << "                </Diagram>\n"
                            << "              </Item>\n";

                chordNames.add (symbol);
            }
        }
    }

    xml << "          </Properties>\n"
        << "        </Staff>\n"
        << "      </Staves>\n";

    if (chordNames.size() > 0)
        xml << "      <Properties>\n"
            << "        <Property name=\"DiagramCollection\">\n"
            << "          <Items>\n" << diagramsXml
            << "          </Items>\n"
            << "        </Property>\n"
            << "      </Properties>\n";

    xml << "    </Track>\n"
        << "  </Tracks>\n"
        << "  <MasterBars>\n";

    juce::StringArray diagrammedChords;

    int beatId = 0;
    int noteId = 0;
    int barId = 0;
    int voiceId = 0;

    juce::String beatsXml, notesXml, rhythmsXml, barsXml, voicesXml;

    const auto addRhythm = [&rhythmsXml] (int id, const GuitarProLength& length)
    {
        rhythmsXml << "    <Rhythm id=\"" << id << "\">\n"
                   << "      <NoteValue>" << length.name << "</NoteValue>\n";

        if (length.dots > 0)
            rhythmsXml << "      <AugmentationDot count=\"" << length.dots << "\"/>\n";

        if (length.triplet)
            rhythmsXml << "      <PrimaryTuplet num=\"3\" den=\"2\"/>\n";

        rhythmsXml << "    </Rhythm>\n";
    };

    const auto plannedBars = GuitarProRhythm::plan (track, firstMeasure, lastMeasure);

    // A hammer-on or pull-off is marked on both of its notes: the score has it on
    // the one it sounds.
    std::set<const ScoreNote*> legatoOrigins;
    {
        std::array<const ScoreNote*, kMaxStrings> last {};

        for (int m = firstMeasure; m <= lastMeasure && juce::isPositiveAndBelow (m, (int) track.measures.size()); ++m)
            for (const auto* note : track.measures[(size_t) m].collectNotes())
            {
                auto& previous = last[(size_t) juce::jlimit (0, kMaxStrings - 1, note->stringIndex)];

                if (previous != nullptr && (note->hasTechnique (ScoreTechnique::Type::hammerOn)
                                              || note->hasTechnique (ScoreTechnique::Type::pullOff)))
                    legatoOrigins.insert (previous);

                previous = note;
            }
    }

    for (int measureIndex = firstMeasure; measureIndex <= lastMeasure; ++measureIndex)
    {
        if (! juce::isPositiveAndBelow (measureIndex, (int) track.measures.size()))
            break;

        const auto& measure = track.measures[(size_t) measureIndex];

        xml << "    <MasterBar>\n"
            << "      <Time>" << measure.timeSignatureNumerator << "/"
            << measure.timeSignatureDenominator << "</Time>\n"
            << "      <Bars>" << barId << "</Bars>\n";   // SPEC-SWEEP NE-4: one bar per track

        if (options.chordDiagrams)
        {
            for (const auto& [beat, symbol] : measure.chordSymbols)
            {
                juce::ignoreUnused (beat);

                // notation-export 2.2: a diagram at the first occurrence of each
                // chord, not at every one.
                if (! diagrammedChords.contains (symbol))
                {
                    diagrammedChords.add (symbol);
                    xml << "      <Chord firstOccurrence=\"true\">" << escapeXml (symbol)
                        << "</Chord>\n";
                }
                else
                {
                    xml << "      <Chord>" << escapeXml (symbol) << "</Chord>\n";
                }
            }
        }

        xml << "    </MasterBar>\n";

        /*  SPEC-SWEEP NE-4 (notation-export 2.2): GPIF's structure - the bar
            lists its voices, a voice its beats, a beat its notes (all the
            notes struck together) and its rhythm; a gap is a beat with no
            notes. It was one beat per note with no bars or voices, which put a
            chord's notes one after another and no reader could place them. */
        juce::String voiceList;
        juce::StringArray chordsPlaced;   // SPEC-SWEEP NE-13: the first note at a symbol carries it

        const auto& bar = plannedBars[(size_t) (measureIndex - firstMeasure)];
        const bool silent = std::all_of (bar.voices.begin(), bar.voices.end(), [] (const auto& v) { return v.empty(); });

        for (size_t v = 0; v < bar.voices.size(); ++v)
        {
            if (bar.voices[v].empty() && ! (silent && v == 0))
            {
                voiceList << (v > 0 ? " " : "") << "-1";
                continue;
            }

            juce::String beatList;
            int position = 0;

            const auto restUntil = [&] (int tick)
            {
                for (const auto& length : GuitarProRhythm::split (tick - position))
                {
                    beatsXml << "    <Beat id=\"" << beatId << "\">\n"
                             << "      <Rhythm ref=\"" << beatId << "\"/>\n"
                             << "    </Beat>\n";
                    addRhythm (beatId, length);
                    beatList << (beatList.isEmpty() ? "" : " ") << beatId++;
                }

                position = juce::jmax (position, tick);
            };

            for (const auto& struck : bar.voices[v])
            {
                restUntil (struck.start);
                const auto lengths = GuitarProRhythm::split (struck.end - struck.start);

                for (size_t piece = 0; piece < lengths.size(); ++piece)
                {
                    const bool begins = piece == 0 && ! struck.tiedIn;
                    const bool ends = piece + 1 == lengths.size() && ! struck.tiedOut;
                    juce::String noteList;

                    for (size_t k = 0; k < struck.notes.size(); ++k)
                        noteList << (k > 0 ? " " : "") << (noteId + (int) k);

                    beatsXml << "    <Beat id=\"" << beatId << "\">\n"
                             << "      <Notes>" << noteList << "</Notes>\n"
                             << "      <Rhythm ref=\"" << beatId << "\"/>\n";

                    if (begins)
                    {
                        const auto& first = *struck.notes.front();

                        // SPEC-SWEEP NE-13: the beat names its chord's diagram.
                        for (const auto& [beat, symbol] : measure.chordSymbols)
                            if (std::abs (first.startBeat - beat) < 1.0e-6 && ! chordsPlaced.contains (symbol + "@" + juce::String (beat))
                                  && chordNames.contains (symbol))
                            {
                                beatsXml << "      <Chord>" << chordNames.indexOf (symbol) << "</Chord>\n";
                                chordsPlaced.add (symbol + "@" + juce::String (beat));
                            }

                        writeGpifBeatProperties (beatsXml, struck.notes);
                    }

                    beatsXml << "    </Beat>\n";
                    addRhythm (beatId, lengths[piece]);
                    beatList << (beatList.isEmpty() ? "" : " ") << beatId++;

                    for (const auto* note : struck.notes)
                        writeGpifNote (notesXml, noteId++, *note, track, begins, ends, legatoOrigins.count (note) > 0);
                }

                position = juce::jmax (position, struck.end);
            }

            restUntil (bar.ticks);

            voicesXml << "    <Voice id=\"" << voiceId << "\">\n"
                      << "      <Beats>" << beatList << "</Beats>\n"
                      << "    </Voice>\n";

            voiceList << (v > 0 ? " " : "") << voiceId++;
        }

        barsXml << "    <Bar id=\"" << barId << "\">\n"
                << "      <Voices>" << voiceList << "</Voices>\n"
                << "    </Bar>\n";

        ++barId;
    }

    xml << "  </MasterBars>\n"
        << "  <Bars>\n" << barsXml << "  </Bars>\n"       // SPEC-SWEEP NE-4
        << "  <Voices>\n" << voicesXml << "  </Voices>\n"
        << "  <Beats>\n" << beatsXml << "  </Beats>\n"
        << "  <Notes>\n" << notesXml << "  </Notes>\n"
        << "  <Rhythms>\n" << rhythmsXml << "  </Rhythms>\n"
        << "</GPIF>\n";

    return xml;
}

bool NotationExporter::writeGuitarPro (const PerformanceScore& score, const juce::File& destination,
                                       const NotationExportOptions& options)
{
    const auto xml = renderGuitarProXml (score, options);

    /*  A `.gp` file is a zip with the GPIF score inside it.

        JUCE can write a zip, so the container is real rather than approximated.
        Guitar Pro 7 and 8 open the result; older versions read `.gp5`, which is
        a different, binary format this does not write, and the export dialog
        says so rather than producing a file that silently will not open. */
    juce::ZipFile::Builder builder;

    auto xmlData = std::make_unique<juce::MemoryInputStream> (
        xml.toRawUTF8(), xml.getNumBytesAsUTF8(), true);

    builder.addEntry (new juce::MemoryInputStream ("7.0", 3, true), 9, "VERSION", juce::Time::getCurrentTime());
    builder.addEntry (xmlData.release(), 9, "Content/score.gpif",
                      juce::Time::getCurrentTime());

    double progress = 0.0;

    if (! MidiFileWriter::replaceWith (destination, [&builder, &progress] (juce::OutputStream& out)
                                       {
                                           return builder.writeToStream (out, &progress);
                                       }))
    {
        lastError = "Could not write the Guitar Pro bundle.";
        return false;
    }

    return true;
}

//==============================================================================
bool NotationImporter::canRead (const juce::File& file)
{
    const auto extension = file.getFileExtension().toLowerCase();

    // Stated rather than implied: these are the formats that are actually
    // parsed. `.gpx` (Guitar Pro 6) and `.ptb` (PowerTab) are proprietary and
    // are reported as unsupported, with what to do instead, rather than failed.
    return extension == ".txt" || extension == ".tab"
        || extension == ".md" || extension == ".html" || extension == ".htm"
        || extension == ".musicxml" || extension == ".xml" || extension == ".mxl"
        || extension == ".mid" || extension == ".midi"
        || extension == ".gp3" || extension == ".gp4" || extension == ".gp5"
        || extension == ".gp";   // SPEC-SWEEP NE-4
}

NotationImporter::FileKind NotationImporter::detectKind (const juce::File& file)
{
    const auto extension = file.getFileExtension().toLowerCase();

    juce::uint8 head[64] = {};
    size_t got = 0;

    if (auto stream = file.createInputStream())
        got = (size_t) juce::jmax (0, stream->read (head, (int) sizeof (head)));

    if (GuitarProLegacyReader::looksLikeLegacyGuitarPro (head, got))   return FileKind::guitarProLegacy;
    if (GuitarProLegacyReader::looksLikeGpx (head, got))               return FileKind::guitarProGpx;
    if (GuitarProLegacyReader::looksLikePowerTab (head, got))          return FileKind::powerTab;
    if (got >= 4 && std::memcmp (head, "MThd", 4) == 0)                return FileKind::midi;

    if (got >= 4 && head[0] == 'P' && head[1] == 'K' && head[2] == 3 && head[3] == 4)
    {
        if (extension == ".mxl")
            return FileKind::compressedMusicXml;

        juce::ZipFile zip (file);
        for (int i = 0; i < zip.getNumEntries(); ++i)
            if (auto* entry = zip.getEntry (i))
                if (entry->filename.endsWithIgnoreCase ("score.gpif"))
                    return FileKind::guitarPro7;

        return FileKind::compressedMusicXml;
    }

    if (extension == ".gp3" || extension == ".gp4" || extension == ".gp5") return FileKind::guitarProLegacy;
    if (extension == ".gpx")                                                return FileKind::guitarProGpx;
    if (extension == ".ptb")                                                return FileKind::powerTab;
    if (extension == ".gp")                                                 return FileKind::guitarPro7;
    if (extension == ".mid" || extension == ".midi")                        return FileKind::midi;
    if (extension == ".mxl")                                                return FileKind::compressedMusicXml;

    if (extension == ".musicxml" || extension == ".xml")
        return FileKind::musicXml;

    const juce::String text = UntrustedText::fromBytes (head, (size_t) got).trimStart();
    if (text.startsWith ("<?xml") && (text.contains ("score-") || extension.isEmpty()))
        return FileKind::musicXml;

    return FileKind::asciiTab;
}

bool NotationImporter::read (const juce::File& file, PerformanceScore& destination)
{
    lastError.clear();
    lastDiagnostics = {};
    lastFileKind = FileKind::unknown;

    if (! file.existsAsFile())
    {
        lastError = "No such file: " + file.getFullPathName();
        return false;
    }

    lastFileKind = detectKind (file);
    switch (lastFileKind)
    {
        case FileKind::guitarPro7:
            return readGuitarPro (file, destination);   // SPEC-SWEEP NE-4

        case FileKind::compressedMusicXml:
            return readCompressedMusicXml (file, destination);

        case FileKind::guitarProLegacy:
        {
            juce::MemoryBlock bytes;
            if (! file.loadFileAsData (bytes))
            {
                lastError = "Could not read " + file.getFullPathName();
                return false;
            }
            return readGuitarProLegacy (bytes.getData(), bytes.getSize(), destination);
        }

        case FileKind::guitarProGpx:
            lastError = "Guitar Pro 6 (.gpx) is a proprietary container Luthier cannot open. "
                        "In Guitar Pro, use File > Save As to write a .gp (Guitar Pro 7/8) or .gp5 file, "
                        "or export MusicXML, and open that instead.";
            return false;

        case FileKind::powerTab:
            lastError = "PowerTab (.ptb) is a proprietary binary format Luthier cannot open. "
                        "Export it as MusicXML, MIDI or ASCII tab from PowerTab and open that instead.";
            return false;

        case FileKind::midi:
            return readMidi (file, destination);

        case FileKind::musicXml:
            return readMusicXml (UntrustedText::loadFile (file), destination);

        case FileKind::asciiTab:
        case FileKind::unknown:
            break;
    }

    return readAsciiTab (UntrustedText::loadFile (file), destination);
}

bool NotationImporter::readGuitarProLegacy (const void* data, size_t numBytes, PerformanceScore& destination)
{
    lastError.clear();
    lastDiagnostics = {};

    if (! GuitarProLegacyReader::looksLikeLegacyGuitarPro (data, numBytes))
    {
        lastError = "That does not look like a Guitar Pro 3, 4 or 5 file. "
                    "If it came from Guitar Pro, export it as MusicXML from there and open that instead.";
        return false;
    }

    GuitarProLegacyReader reader;
    const bool ok = reader.read (data, numBytes, destination, &lastDiagnostics, preferredTrack);

    if (! ok)
        lastError = reader.getLastError();

    return ok;
}

bool NotationImporter::readCompressedMusicXml (const juce::File& file, PerformanceScore& destination)
{
    lastError.clear();
    lastDiagnostics = {};

    juce::ZipFile zip (file);
    constexpr juce::int64 kMaxEntryBytes = 64ll * 1024 * 1024;

    auto readEntry = [&] (int index) -> juce::String
    {
        const auto* entry = zip.getEntry (index);
        if (entry == nullptr || entry->uncompressedSize > kMaxEntryBytes)
            return {};

        std::unique_ptr<juce::InputStream> stream (zip.createStreamForEntry (index));
        if (stream == nullptr)
            return juce::String();
        juce::MemoryBlock bytes;
        stream->readIntoMemoryBlock (bytes);
        return UntrustedText::fromBytes (bytes.getData(), bytes.getSize());
    };

    juce::String rootPath;

    for (int i = 0; i < zip.getNumEntries(); ++i)
        if (auto* entry = zip.getEntry (i))
            if (entry->filename.equalsIgnoreCase ("META-INF/container.xml"))
                if (auto xml = juce::parseXML (readEntry (i)))
                    if (auto* roots = xml->getChildByName ("rootfiles"))
                        if (auto* root = roots->getChildByName ("rootfile"))
                            rootPath = root->getStringAttribute ("full-path");

    int index = rootPath.isNotEmpty() ? zip.getIndexOfFileName (rootPath, true) : -1;

    for (int i = 0; index < 0 && i < zip.getNumEntries(); ++i)
        if (auto* entry = zip.getEntry (i))
            if (! entry->filename.startsWithIgnoreCase ("META-INF")
                && (entry->filename.endsWithIgnoreCase (".xml") || entry->filename.endsWithIgnoreCase (".musicxml")))
                index = i;

    if (index < 0)
    {
        lastError = file.getFileName() + " is not a compressed MusicXML file (no score inside).";
        return false;
    }

    const auto text = readEntry (index);

    if (text.isEmpty())
    {
        lastError = "The score inside " + file.getFileName() + " is empty or too large to open.";
        return false;
    }

    return readMusicXml (text, destination);
}

//==============================================================================
namespace
{
    /** A generic multi-track or multi-channel MIDI file is a whole band. The tab
        wants one guitar-like part: the part with a guitar/bass program, else the
        busiest pitched one. Drums (channel 10) never become tab. The conductor
        events (tempo, meter, key) are kept. Returns false when the file already
        is one part, or cannot be re-read. */
    bool chooseMelodicPart (const void* data, size_t numBytes, juce::MemoryBlock& out, juce::String& note)
    {
        if (numBytes > 32u * 1024u * 1024u)
            return false;

        juce::MemoryInputStream in (data, numBytes, false);
        juce::MidiFile file;

        if (! file.readFrom (in) || file.getTimeFormat() <= 0 || file.getNumTracks() > 256)
            return false;

        struct Group { int track = 0, channel = 0, notes = 0, program = -1; };
        std::map<std::pair<int, int>, Group> groups;
        int drumNotes = 0;

        for (int t = 0; t < file.getNumTracks(); ++t)
        {
            const auto* seq = file.getTrack (t);
            for (int i = 0; seq != nullptr && i < seq->getNumEvents(); ++i)
            {
                const auto& m = seq->getEventPointer (i)->message;

                // NotationExporter's one-track-per-string layout is one part, not a band.
                if (m.isTrackNameEvent() && m.getTextFromTextMetaEvent().startsWith ("String "))
                    return false;

                const int ch = m.getChannel();
                if (ch < 1)
                    continue;

                auto& g = groups[{ t, ch }];
                g.track = t;
                g.channel = ch;

                if (m.isNoteOn())
                {
                    if (ch == 10) ++drumNotes; else ++g.notes;
                }
                else if (m.isProgramChange() && g.program < 0)
                    g.program = m.getProgramChangeNumber();
            }
        }

        std::vector<Group> candidates;
        for (const auto& [key, g] : groups)
            if (g.notes > 0 && g.channel != 10)
                candidates.push_back (g);

        if (candidates.empty() || (candidates.size() == 1 && drumNotes == 0))
            return false;

        const auto weight = [] (const Group& g)
        {
            double w = g.notes;
            if (g.program >= 24 && g.program <= 31) w += 1.0e6;      // guitars
            else if (g.program >= 32 && g.program <= 39) w += 5.0e5; // basses
            return w;
        };

        const Group* best = &candidates.front();
        for (const auto& g : candidates)
            if (weight (g) > weight (*best))
                best = &g;

        juce::MidiFile rebuilt;
        rebuilt.setTicksPerQuarterNote (file.getTimeFormat());

        juce::MidiMessageSequence conductor, part;
        for (int t = 0; t < file.getNumTracks(); ++t)
        {
            const auto* seq = file.getTrack (t);
            for (int i = 0; seq != nullptr && i < seq->getNumEvents(); ++i)
            {
                const auto& m = seq->getEventPointer (i)->message;
                if (m.isTempoMetaEvent() || m.isTimeSignatureMetaEvent() || m.isKeySignatureMetaEvent())
                    conductor.addEvent (m);
                else if (t == best->track && m.getChannel() == best->channel)
                    part.addEvent (m);
            }
        }

        conductor.updateMatchedPairs();
        part.updateMatchedPairs();
        rebuilt.addTrack (conductor);
        rebuilt.addTrack (part);

        juce::MemoryOutputStream stream;
        if (! rebuilt.writeTo (stream, 1))
            return false;

        out = stream.getMemoryBlock();
        note = "Read track " + juce::String (best->track + 1) + ", channel " + juce::String (best->channel)
               + " of a " + juce::String ((int) candidates.size() + (drumNotes > 0 ? 1 : 0))
               + "-part MIDI file" + (drumNotes > 0 ? " (drums ignored)." : ".");
        return true;
    }
}

//==============================================================================
bool NotationImporter::readMidi (const juce::File& file, PerformanceScore& destination)
{
    lastError.clear();
    lastDiagnostics = {};

    juce::MemoryBlock bytes;

    if (! file.existsAsFile() || ! file.loadFileAsData (bytes))
    {
        lastError = "Could not read " + file.getFullPathName();
        return false;
    }

    return readMidi (bytes.getData(), bytes.getSize(), destination);
}

bool NotationImporter::readMidi (const void* data, size_t numBytes, PerformanceScore& destination)
{
    lastError.clear();
    lastDiagnostics = {};

    constexpr double rate = 48000.0;
    auto performancePtr = std::make_unique<MidiPerformance> (rate);
    auto result = MidiProfiles::importFromMemory (data, numBytes, *performancePtr, rate);

    if (! result.ok)
    {
        lastError = result.error.isNotEmpty() ? result.error : juce::String ("Not a MIDI file.");
        return false;
    }

    // A generic multi-part file: take the guitar-like part, not the whole band.
    juce::String partNote;
    if (result.detectedProfile != MidiProfile::luthier)
    {
        juce::MemoryBlock part;
        if (chooseMelodicPart (data, numBytes, part, partNote))
        {
            auto narrowed = std::make_unique<MidiPerformance> (rate);
            auto narrowedResult = MidiProfiles::importFromMemory (part.getData(), part.getSize(), *narrowed, rate);

            if (narrowedResult.ok)
            {
                performancePtr = std::move (narrowed);
                result = std::move (narrowedResult);
            }
            else
                partNote.clear();
        }
    }

    auto& performance = *performancePtr;

    destination.clear();

    /*  tab-import-export 8.1: the instrument. A generic file says nothing
        about it, so the range of the notes decides: a part that lives below
        the low E and never climbs past C4 is a bass. */
    {
        int lowest = 128, highest = -1;
        for (const auto& entry : performance.getMessages())
        {
            if (entry.message.isNoteOn())
            {
                lowest = juce::jmin (lowest, entry.message.getNoteNumber());
                highest = juce::jmax (highest, entry.message.getNoteNumber());
            }
        }

        auto& track = destination.getTrack (0);
        if (highest >= 0 && highest <= 60 && lowest < 40)
        {
            track.numStrings = 4;
            track.tuning = { { 43, 38, 33, 28, 0, 0, 0, 0, 0, 0, 0, 0 } };
            track.name = "Bass";
            destination.getMeta().tuningName = "Bass";
        }
    }

    performance.toScore (destination);

    if (destination.getTotalNoteCount() == 0)
    {
        lastError = "No notes in that MIDI file.";
        return false;
    }

    const bool luthierProfile = result.detectedProfile == MidiProfile::luthier;
    TabFingering::Result fingering;

    if (! luthierProfile && ! TabFingering::isPlausible (destination))
    {
        fingering = TabFingering::assign (destination);
        lastDiagnostics.warnings.add ("Generic MIDI: strings and frets are a best guess (tab-import-export 8)");
    }

    if (fingering.notesClamped > 0)
        lastDiagnostics.warnings.add (juce::String (fingering.notesClamped)
                                        + " note(s) outside the instrument's range were moved onto it");

    for (const auto& w : result.warnings)
        lastDiagnostics.warnings.add (w);

    if (partNote.isNotEmpty())
        lastDiagnostics.warnings.add (partNote);

    const auto& track = destination.getTrack (0);
    lastDiagnostics.notes = destination.getTotalNoteCount();
    lastDiagnostics.measures = (int) track.measures.size();
    lastDiagnostics.numStrings = track.numStrings;
    lastDiagnostics.tuningFromHeader = luthierProfile;
    lastDiagnostics.tempoFromHeader = true;
    lastDiagnostics.timeSignatureFromHeader = true;
    lastDiagnostics.systems = 1;
    lastDiagnostics.staffLines = track.numStrings;

    return true;
}

bool NotationImporter::readAsciiTab (const juce::String& text, PerformanceScore& destination,
                                     TabImportDiagnostics* diagnostics)
{
    lastError.clear();

    // tab-import-export 7: the dialect-tolerant reader; what it skipped is
    // kept so the panel can say how much of the page was read.
    // The whole-document recovery pipeline (markdown/HTML wrappers, unicode
    // dashes, numbered or reversed strings, UG chord markup, chord-only charts,
    // size and time limits) is the one reader; it wraps the plain reader.
    TabImportPipeline pipeline;
    TabImportDiagnostics recovered;
    const bool ok = pipeline.read (text, destination, &recovered);

    lastDiagnostics = recovered;

    if (diagnostics != nullptr)
        *diagnostics = lastDiagnostics;

    if (! ok)
        lastError = pipeline.getLastError();

    return ok;
}

bool NotationImporter::readMusicXml (const juce::String& text, PerformanceScore& destination)
{
    lastError.clear();
    lastDiagnostics = {};

    auto xml = juce::parseXML (text);

    if (xml == nullptr)
    {
        lastError = "That file is not valid XML.";
        return false;
    }

    if (xml->hasTagName ("score-timewise"))
    {
        lastError = "That MusicXML file is time-wise (score-timewise), which Luthier does not read. "
                    "Re-export it as part-wise MusicXML (the default in most notation programs).";
        return false;
    }

    // Which part: the first with string/fret data (a tab part), else the first
    // pitched part that is not percussion, else the first.
    const juce::XmlElement* part = nullptr;
    {
        const juce::XmlElement* firstPitched = nullptr;
        int partCount = 0;

        for (auto* candidate : xml->getChildWithTagNameIterator ("part"))
        {
            ++partCount;
            if (partCount > 256)
                break;

            bool hasFret = false, hasPitch = false, percussion = false;
            int scanned = 0;

            for (auto* m : candidate->getChildWithTagNameIterator ("measure"))
            {
                if (++scanned > 64)
                    break;

                if (auto* a = m->getChildByName ("attributes"))
                    if (auto* clef = a->getChildByName ("clef"))
                        if (clef->getChildElementAllSubText ("sign", {}).equalsIgnoreCase ("percussion"))
                            percussion = true;

                for (auto* n : m->getChildWithTagNameIterator ("note"))
                {
                    if (n->getChildByName ("pitch") != nullptr) hasPitch = true;
                    if (auto* nt = n->getChildByName ("notations"))
                        if (auto* tech = nt->getChildByName ("technical"))
                            if (tech->getChildByName ("fret") != nullptr)
                                hasFret = true;
                }

                if (hasFret)
                    break;
            }

            if (hasFret && ! percussion)
            {
                part = candidate;
                break;
            }

            if (hasPitch && ! percussion && firstPitched == nullptr)
                firstPitched = candidate;
        }

        if (part == nullptr)
            part = firstPitched != nullptr ? firstPitched : xml->getChildByName ("part");
    }

    if (part == nullptr)
    {
        lastError = "That MusicXML file has no part to read.";
        return false;
    }

    destination.clear();

    double tempo = 120.0;
    int numerator = 4, denominator = 4;

    if (auto* firstMeasure = part->getChildByName ("measure"))
    {
        if (auto* attributes = firstMeasure->getChildByName ("attributes"))
            if (auto* time = attributes->getChildByName ("time"))
            {
                numerator = time->getChildElementAllSubText ("beats", "4").getIntValue();
                denominator = time->getChildElementAllSubText ("beat-type", "4").getIntValue();
            }

        for (auto* direction : firstMeasure->getChildWithTagNameIterator ("direction"))
        {
            if (auto* sound = direction->getChildByName ("sound"))
                if (sound->hasAttribute ("tempo"))
                {
                    tempo = sound->getDoubleAttribute ("tempo", 120.0);
                    break;
                }
        }

        tempo = juce::jlimit (20.0, 400.0, tempo);
    }

    destination.beginCapture (tempo, juce::jmax (1, numerator), juce::jmax (1, denominator));

    auto& track = destination.getTrack (0);

    int divisions = 480;
    double beat = 0.0;
    int notesRead = 0;
    int transposeSemitones = 0;
    bool anyFretData = false, anyFretless = false;
    std::vector<int> tuningByLine;               // MusicXML line 1 = lowest string

    // A note is held open until the next one on its string (or the end), so a
    // tie can lengthen it.
    struct Open { bool open = false; double end = 0.0; };
    std::array<Open, kMaxStrings> openNotes {};

    auto flushString = [&] (int stringIndex, double at)
    {
        auto& o = openNotes[(size_t) juce::jlimit (0, kMaxStrings - 1, stringIndex)];
        if (o.open)
        {
            destination.noteEnded (stringIndex, juce::jmin (o.end, at));
            o.open = false;
        }
    };

    double metre = (double) juce::jmax (1, numerator) * 4.0 / (double) juce::jmax (1, denominator);
    const double firstMetre = metre;
    bool metreChanges = false;

    // What a bar says of itself holds from where it is said, and only what it says: a
    // key change mid-piece carries no <divisions>, and does not change them.
    const auto applyAttributes = [&] (const juce::XmlElement& attributes)
    {
        if (auto* value = attributes.getChildByName ("divisions"))
            divisions = juce::jmax (1, value->getAllSubText().getIntValue());

        if (auto* time = attributes.getChildByName ("time"))
            if (const int beats = time->getChildElementAllSubText ("beats", "0").getIntValue(),
                          type = time->getChildElementAllSubText ("beat-type", "0").getIntValue();
                beats > 0 && type > 0)
            {
                metre = (double) juce::jmin (64, beats) * 4.0 / (double) juce::jmin (64, type);
                metreChanges = metreChanges || std::abs (metre - firstMetre) > 1.0e-9;
            }

        if (auto* transpose = attributes.getChildByName ("transpose"))
            transposeSemitones = juce::jlimit (-48, 48,
                                               transpose->getChildElementAllSubText ("chromatic", "0").getIntValue()
                                               + 12 * transpose->getChildElementAllSubText ("octave-change", "0").getIntValue());

        if (auto* details = attributes.getChildByName ("staff-details"))
        {
            if (auto* lines = details->getChildByName ("staff-lines"))
            {
                track.numStrings = juce::jlimit (1, kMaxStrings, lines->getAllSubText().getIntValue());
                tuningByLine.assign ((size_t) track.numStrings + 1, -1);
            }
            else if (tuningByLine.empty())
            {
                tuningByLine.assign ((size_t) track.numStrings + 1, -1);
            }

            for (auto* st : details->getChildWithTagNameIterator ("staff-tuning"))
            {
                const int line = st->getIntAttribute ("line", 0);
                if (line < 1 || line > track.numStrings)
                    continue;

                static const int offs[7] = { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G
                const auto stepName = st->getChildElementAllSubText ("tuning-step", "E");
                const int idx = juce::jlimit (0, 6, (int) (stepName.isEmpty() ? 4 : stepName[0] - 'A'));
                const int midi = (st->getChildElementAllSubText ("tuning-octave", "2").getIntValue() + 1) * 12
                                   + offs[idx] + st->getChildElementAllSubText ("tuning-alter", "0").getIntValue();
                tuningByLine[(size_t) line] = juce::jlimit (0, 127, midi);
            }

            bool complete = ! tuningByLine.empty();
            for (int line = 1; line <= track.numStrings && complete; ++line)
                complete = tuningByLine[(size_t) line] >= 0;

            if (complete)
                for (int line = 1; line <= track.numStrings; ++line)
                    track.tuning[(size_t) (track.numStrings - line)] = tuningByLine[(size_t) line];

            if (auto* capo = details->getChildByName ("capo"))
                track.capoFret = juce::jlimit (0, 24, capo->getAllSubText().getIntValue());
        }
    };

    // How far into itself a bar's notes and rests reach.
    const auto contentOf = [&divisions] (const juce::XmlElement& measure)
    {
        int perBeat = divisions;
        double at = 0.0, furthest = 0.0;

        for (auto* element : measure.getChildIterator())
        {
            if (element->hasTagName ("attributes"))
                if (auto* value = element->getChildByName ("divisions"))
                    perBeat = juce::jmax (1, value->getAllSubText().getIntValue());

            const double length = element->getChildElementAllSubText ("duration", "0").getDoubleValue() / (double) perBeat;

            if (element->hasTagName ("backup"))
                at = juce::jmax (0.0, at - length);
            else if (element->hasTagName ("forward") || (element->hasTagName ("note") && element->getChildByName ("chord") == nullptr))
                at += length;

            furthest = juce::jmax (furthest, at);
        }

        return furthest;
    };

    int measureIndex = 0;
    double measureStart = 0.0;

    for (auto* measure : part->getChildWithTagNameIterator ("measure"))
    {
        /*  A bar is as long as its metre says, whatever its notes add up to: older
            exports let a note ring past the bar line. One marked implicit has the
            length of what is in it, and at the start of the piece it is a pickup,
            which ends on the first bar line. */
        const bool implicit = measure->getStringAttribute ("implicit") == "yes"
                                || (measureIndex == 0 && measure->getStringAttribute ("number") == "0");
        const double content = implicit ? contentOf (*measure) : 0.0;
        const bool partial = implicit && content > 1.0e-6 && content < metre - 1.0e-6;

        if (partial && measureIndex == 0)
            measureStart = metre - content;

        beat = measureStart;
        double voiceBeat = beat;
        double pendingGraceBeats = 0.0;   // SPEC-SWEEP NE-9
        double lastNoteStart = beat;   // where a <chord/> note starts

        for (auto* element : measure->getChildIterator())
        {
            if (element->hasTagName ("attributes"))
            {
                applyAttributes (*element);
                continue;
            }

            if (element->hasTagName ("backup"))
            {
                const double duration =
                    element->getChildElementAllSubText ("duration", "0").getDoubleValue()
                      / (double) divisions;

                voiceBeat = juce::jmax (beat, voiceBeat - duration);
                continue;
            }

            if (element->hasTagName ("forward"))
            {
                voiceBeat += element->getChildElementAllSubText ("duration", "0").getDoubleValue()
                               / (double) divisions;
                continue;
            }

            if (! element->hasTagName ("note"))
                continue;

            const double duration =
                element->getChildElementAllSubText ("duration", "0").getDoubleValue()
                  / (double) divisions;

            const bool isChord = element->getChildByName ("chord") != nullptr;
            const bool isRest = element->getChildByName ("rest") != nullptr;

            if (isRest)
            {
                voiceBeat += duration;
                continue;
            }

            int stringNumber = 0, fret = 0;

            if (auto* notations = element->getChildByName ("notations"))
            {
                if (auto* technical = notations->getChildByName ("technical"))
                {
                    stringNumber = technical->getChildElementAllSubText ("string", "0").getIntValue();
                    fret = technical->getChildElementAllSubText ("fret", "0").getIntValue();
                }
            }

            // MusicXML numbers strings from 1 = the highest, the score from
            // 0 = the highest.
            if (stringNumber > 0) anyFretData = true; else anyFretless = true;

            const int stringIndex = (stringNumber > 0)
                                      ? juce::jlimit (0, juce::jmax (1, track.numStrings) - 1, stringNumber - 1)
                                      : 0;

            int midiNote = 60;
            bool havePitch = false;

            if (auto* pitch = element->getChildByName ("pitch"))
            {
                havePitch = true;
                const auto step = pitch->getChildElementAllSubText ("step", "C");
                const int alter = pitch->getChildElementAllSubText ("alter", "0").getIntValue();
                const int octave = pitch->getChildElementAllSubText ("octave", "4").getIntValue();

                static const char* const letters = "CDEFGAB";
                static const int offsets[7] = { 0, 2, 4, 5, 7, 9, 11 };

                int letterIndex = 0;

                for (int i = 0; i < 7; ++i)
                    if (step[0] == letters[i])
                        letterIndex = i;

                midiNote = juce::jlimit (0, 127,
                                         (octave + 1) * 12 + offsets[letterIndex] + alter + transposeSemitones);
            }
            else if (stringNumber > 0)
            {
                midiNote = juce::jlimit (0, 127, track.tuning[(size_t) stringIndex] + track.capoFret + fret);
            }

            juce::ignoreUnused (havePitch);

            bool tieStop = false;
            for (auto* tie : element->getChildWithTagNameIterator ("tie"))
                if (tie->getStringAttribute ("type") == "stop")
                    tieStop = true;
            if (auto* notations = element->getChildByName ("notations"))
                for (auto* tied : notations->getChildWithTagNameIterator ("tied"))
                    if (tied->getStringAttribute ("type") == "stop")
                        tieStop = true;

            // SPEC-SWEEP NE-9: a grace note takes the first eighth of a beat
            // of the note it leads into, as the writer made it.
            if (element->getChildByName ("grace") != nullptr)
            {
                constexpr double graceLength = 0.125;
                flushString (stringIndex, voiceBeat);
                destination.noteStarted (stringIndex, fret, midiNote, 440.0, 0.8, voiceBeat);
                destination.noteEnded (stringIndex, voiceBeat + graceLength);
                pendingGraceBeats = graceLength;
                ++notesRead;
                continue;
            }

            // A <chord/> note sounds with the note before it; voiceBeat has
            // already moved past that one.
            double startBeat = isChord ? lastNoteStart : voiceBeat;
            double soundingBeats = duration;

            if (! isChord && pendingGraceBeats > 0.0)
            {
                startBeat += pendingGraceBeats;
                soundingBeats = juce::jmax (0.0625, duration - pendingGraceBeats);
                pendingGraceBeats = 0.0;
            }

            lastNoteStart = startBeat;

            // A tied note lengthens the one it continues rather than restarting.
            if (tieStop)
            {
                auto& o = openNotes[(size_t) stringIndex];
                // Ends at the tie or, being shorter than the least length read, past it.
                if (o.open && o.end > startBeat - 1.0e-3)
                {
                    o.end = startBeat + juce::jmax (0.0625, soundingBeats);
                    if (! isChord)
                        voiceBeat = startBeat + soundingBeats;
                    continue;
                }
            }

            flushString (stringIndex, startBeat);
            destination.noteStarted (stringIndex, fret, midiNote, 440.0 * std::pow (2.0, (midiNote - 69) / 12.0), 0.8, startBeat);

            // The techniques MusicXML carries, read back.
            if (auto* notations = element->getChildByName ("notations"))
            {
                if (auto* technical = notations->getChildByName ("technical"))
                {
                    if (technical->getChildByName ("hammer-on") != nullptr)
                        destination.addTechnique (stringIndex, { ScoreTechnique::Type::hammerOn });

                    if (technical->getChildByName ("pull-off") != nullptr)
                        destination.addTechnique (stringIndex, { ScoreTechnique::Type::pullOff });

                    if (technical->getChildByName ("tap") != nullptr)
                        destination.addTechnique (stringIndex, { ScoreTechnique::Type::tap });

                    if (auto* bend = technical->getChildByName ("bend"))
                    {
                        ScoreTechnique technique;
                        technique.type = (bend->getChildByName ("pre-bend") != nullptr)
                                           ? ScoreTechnique::Type::preBend
                                           : (bend->getChildByName ("release") != nullptr)
                                               ? ScoreTechnique::Type::bendRelease
                                               : ScoreTechnique::Type::bend;

                        technique.value = bend->getChildElementAllSubText ("bend-alter",
                                                                          "0").getDoubleValue();

                        destination.addTechnique (stringIndex, technique);
                    }

                    if (auto* harmonic = technical->getChildByName ("harmonic"))
                        destination.addTechnique (
                            stringIndex,
                            { harmonic->getChildByName ("natural") != nullptr
                                ? ScoreTechnique::Type::naturalHarmonic
                                : ScoreTechnique::Type::artificialHarmonic });

                    if (technical->getChildByName ("up-bow") != nullptr)
                        destination.addTechnique (stringIndex, { ScoreTechnique::Type::pickStrokeUp });

                    if (technical->getChildByName ("down-bow") != nullptr)
                        destination.addTechnique (stringIndex, { ScoreTechnique::Type::pickStrokeDown });

                    for (auto* other : technical->getChildWithTagNameIterator ("other-technical"))   // as the writer names them
                    {
                        const auto name = other->getAllSubText().trim();

                        if (name == "palm-mute")      destination.addTechnique (stringIndex, { ScoreTechnique::Type::palmMute });
                        else if (name == "dead-note") destination.addTechnique (stringIndex, { ScoreTechnique::Type::deadNote });
                    }
                }

                for (auto* ornaments : notations->getChildWithTagNameIterator ("ornaments"))
                {
                    if (ornaments->getChildByName ("wavy-line") != nullptr)
                        destination.addTechnique (stringIndex, { ScoreTechnique::Type::vibrato });

                    if (ornaments->getChildByName ("trill-mark") != nullptr)
                        destination.addTechnique (stringIndex, { ScoreTechnique::Type::trill });
                }

                for (auto* articulations : notations->getChildWithTagNameIterator ("articulations"))
                {
                    if (articulations->getChildByName ("accent") != nullptr)
                        destination.addTechnique (stringIndex, { ScoreTechnique::Type::accent });

                    if (articulations->getChildByName ("staccato") != nullptr)
                        destination.addTechnique (stringIndex, { ScoreTechnique::Type::staccato });
                }

                for (auto* tied : notations->getChildWithTagNameIterator ("tied"))
                    if (tied->getStringAttribute ("type") == "let-ring")
                        destination.addTechnique (stringIndex, { ScoreTechnique::Type::letRing });

                if (notations->getChildByName ("slide") != nullptr)
                    destination.addTechnique (stringIndex, { ScoreTechnique::Type::slideShift });

                if (notations->getChildByName ("glissando") != nullptr)
                    destination.addTechnique (stringIndex, { ScoreTechnique::Type::slideLegato });
            }

            openNotes[(size_t) stringIndex].open = true;
            openNotes[(size_t) stringIndex].end = startBeat + juce::jmax (0.0625, soundingBeats);

            ++notesRead;

            if (! isChord)
                voiceBeat = startBeat + soundingBeats;   // SPEC-SWEEP NE-9: the grace's time included
        }

        measureStart += partial ? content : metre;
        ++measureIndex;
    }

    for (int i = 0; i < kMaxStrings; ++i)
        flushString (i, 1.0e12);

    destination.endCapture (measureStart);

    if (metreChanges)
        lastDiagnostics.warnings.add ("The time signature changes during the piece; bar lines use the first one.");

    if (notesRead == 0)
    {
        lastError = "That MusicXML file contains no notes.";
        return false;
    }

    // Notation-only MusicXML (MuseScore, Finale, Sibelius staff exports) has
    // pitches and no strings: finger it the way a MIDI import is.
    if (anyFretless && ! anyFretData)
    {
        const auto result = TabFingering::assign (destination, 0, 24);
        lastDiagnostics.notes = notesRead;
        lastDiagnostics.warnings.add ("That MusicXML has no string/fret data; "
                                      + juce::String (result.notesFingered) + " notes were fingered automatically.");
    }

    return true;
}

//==============================================================================
// SPEC-SWEEP NE-4: Guitar Pro 7/8.
//==============================================================================
bool NotationImporter::readGuitarPro (const juce::File& file, PerformanceScore& destination)
{
    juce::ZipFile zip (file);

    for (int i = 0; i < zip.getNumEntries(); ++i)
    {
        const auto* entry = zip.getEntry (i);

        if (entry == nullptr || ! entry->filename.endsWithIgnoreCase ("score.gpif"))
            continue;

        if (entry->uncompressedSize > 64ll * 1024 * 1024)
        {
            lastError = file.getFileName() + " holds a score too large to open.";
            return false;
        }

        std::unique_ptr<juce::InputStream> stream (zip.createStreamForEntry (i));

        if (stream == nullptr)
            break;

        juce::MemoryBlock bytes;
        stream->readIntoMemoryBlock (bytes);
        return readGpif (UntrustedText::fromBytes (bytes.getData(), bytes.getSize()), destination);
    }

    lastError = file.getFileName() + " is not a Guitar Pro 7/8 file (no Content/score.gpif inside).";
    return false;
}

bool NotationImporter::readGpif (const juce::String& text, PerformanceScore& destination)
{
    lastError.clear();
    lastDiagnostics = {};

    const auto root = juce::parseXML (text);

    if (root == nullptr || ! root->hasTagName ("GPIF"))
    {
        lastError = "The Guitar Pro score could not be read.";
        return false;
    }

    // Index each list by id.
    auto indexById = [&root] (const char* listName, const char* itemName)
    {
        std::map<int, const juce::XmlElement*> items;

        if (auto* list = root->getChildByName (listName))
            for (auto* item : list->getChildWithTagNameIterator (itemName))
                items[item->getIntAttribute ("id", -1)] = item;

        return items;
    };

    const auto bars = indexById ("Bars", "Bar");
    const auto voices = indexById ("Voices", "Voice");
    const auto beats = indexById ("Beats", "Beat");
    const auto notes = indexById ("Notes", "Note");
    const auto rhythms = indexById ("Rhythms", "Rhythm");

    auto ids = [] (const juce::String& list)
    {
        std::vector<int> out;

        for (const auto& token : juce::StringArray::fromTokens (list, " ", ""))
            if (token.isNotEmpty())
                out.push_back (token.getIntValue());

        return out;
    };

    auto property = [] (const juce::XmlElement* owner, const char* name) -> const juce::XmlElement*
    {
        if (owner == nullptr)
            return nullptr;

        if (auto* properties = owner->getChildByName ("Properties"))
            for (auto* p : properties->getChildWithTagNameIterator ("Property"))
                if (p->getStringAttribute ("name") == name)
                    return p;

        return nullptr;
    };

    const auto timeOf = [] (const juce::XmlElement& masterBar)
    {
        const auto time = juce::StringArray::fromTokens (masterBar.getChildElementAllSubText ("Time", "4/4"), "/", "");
        return time.size() == 2 ? std::pair { juce::jlimit (1, 64, time[0].getIntValue()), juce::jlimit (1, 64, time[1].getIntValue()) }
                                : std::pair { 4, 4 };
    };

    // ---- the score's header ---------------------------------------------------------
    /*  Guitar Pro keeps the tempo in the master track, "120 2": a number and the note
        that beats it. Luthier's own files had it in <Score> alone, and are told by
        having no master track; their note marks are read as they were written then. */
    const auto* masterTrack = root->getChildByName ("MasterTrack");
    const bool earlyLuthier = masterTrack == nullptr;
    double tempo = root->getChildByName ("Score") != nullptr
                     ? root->getChildByName ("Score")->getChildElementAllSubText ("Tempo", "120").getDoubleValue() : 120.0;

    if (masterTrack != nullptr)
        if (auto* automations = masterTrack->getChildByName ("Automations"))
            for (auto* automation : automations->getChildWithTagNameIterator ("Automation"))
                if (automation->getChildElementAllSubText ("Type", {}) == "Tempo")
                {
                    const auto value = juce::StringArray::fromTokens (automation->getChildElementAllSubText ("Value", {}), " ", "");
                    constexpr double beatsOf[] = { 1.0, 0.5, 1.0, 1.5, 2.0, 3.0 };

                    if (const double bpm = value[0].getDoubleValue(); bpm > 0.0)
                    {
                        tempo = bpm * beatsOf[juce::jlimit (0, 5, value.size() > 1 ? value[1].getIntValue() : 2)];
                        break;
                    }
                }

    int numerator = 4, denominator = 4;

    if (auto* masterBars = root->getChildByName ("MasterBars"))
        if (auto* first = masterBars->getChildByName ("MasterBar"))
            std::tie (numerator, denominator) = timeOf (*first);

    destination.beginCapture (juce::jlimit (20.0, 400.0, tempo > 0.0 ? tempo : 120.0), numerator, denominator);

    if (auto* score = root->getChildByName ("Score"))
    {
        destination.getMeta().title = score->getChildElementAllSubText ("Title", {});
        destination.getMeta().artist = score->getChildElementAllSubText ("Artist", {});
    }

    // ---- which track ------------------------------------------------------------------
    struct Part
    {
        const juce::XmlElement* track = nullptr;
        int staves = 1;
        bool percussion = false;
    };

    std::vector<Part> parts;   // in the order each master bar lists their bars

    {
        const auto tracks = indexById ("Tracks", "Track");
        std::vector<int> order;

        if (masterTrack != nullptr)
            order = ids (masterTrack->getChildElementAllSubText ("Tracks", {}));

        if (order.empty())
            if (auto* list = root->getChildByName ("Tracks"))
                for (auto* item : list->getChildWithTagNameIterator ("Track"))
                    order.push_back (item->getIntAttribute ("id", -1));

        for (const int id : order)
        {
            if (tracks.count (id) == 0)
                continue;

            Part part;
            part.track = tracks.at (id);

            if (auto* staves = part.track->getChildByName ("Staves"))
                part.staves = juce::jmax (1, staves->getNumChildElements());

            if (auto* set = part.track->getChildByName ("InstrumentSet"))
                part.percussion = set->getChildElementAllSubText ("Type", {}).equalsIgnoreCase ("drumKit");

            if (auto* midi = part.track->getChildByName ("GeneralMidi"))
                part.percussion = part.percussion || midi->getStringAttribute ("table").equalsIgnoreCase ("Percussion")
                                    || midi->getChildElementAllSubText ("PrimaryChannel", {}).trim() == "9";

            if (auto* midi = part.track->getChildByName ("MidiConnection"))
                part.percussion = part.percussion || midi->getChildElementAllSubText ("PrimaryChannel", {}).trim() == "9";

            parts.push_back (part);
        }
    }

    // A master bar lists one bar for every staff of every track; -1 stands for a whole track.
    const auto barOf = [&parts] (const std::vector<int>& barIds, size_t wanted)
    {
        size_t index = 0;

        for (size_t p = 0; p < parts.size() && index < barIds.size(); ++p)
        {
            if (p == wanted)
                return barIds[index];

            index += barIds[index] < 0 ? 1u : (size_t) parts[p].staves;
        }

        return parts.empty() && ! barIds.empty() ? barIds.front() : -1;
    };

    const auto voicesOf = [&bars, &voices, &ids] (int barId)
    {
        std::vector<const juce::XmlElement*> found;

        if (bars.count (barId) > 0)
            for (const int id : ids (bars.at (barId)->getChildElementAllSubText ("Voices", {})))
                found.push_back (id >= 0 && voices.count (id) > 0 ? voices.at (id) : nullptr);

        return found;
    };

    size_t chosen = 0;
    {
        const auto hasNotes = [&] (size_t part)
        {
            if (auto* masterBars = root->getChildByName ("MasterBars"))
                for (auto* masterBar : masterBars->getChildWithTagNameIterator ("MasterBar"))
                    for (const auto* voice : voicesOf (barOf (ids (masterBar->getChildElementAllSubText ("Bars", {})), part)))
                        if (voice != nullptr)
                            for (const int id : ids (voice->getChildElementAllSubText ("Beats", {})))
                                if (beats.count (id) > 0 && beats.at (id)->getChildByName ("Notes") != nullptr)
                                    return true;

            return false;
        };

        int firstPitched = juce::isPositiveAndBelow (preferredTrack, (int) parts.size()) && ! parts[(size_t) preferredTrack].percussion
                             && hasNotes ((size_t) preferredTrack) ? preferredTrack : -1;

        for (size_t p = 0; firstPitched < 0 && p < juce::jmin ((size_t) 128, parts.size()); ++p)
            if (! parts[p].percussion && hasNotes (p))
                firstPitched = (int) p;

        if (firstPitched < 0 && ! parts.empty())
        {
            lastError = "That Guitar Pro file has no pitched notes Luthier can read.";
            return false;
        }

        chosen = (size_t) juce::jmax (0, firstPitched);

        if (parts.size() > 1)
        {
            juce::StringArray names;

            for (size_t p = 0; p < parts.size(); ++p)
                names.add (juce::String ((int) p + 1) + " " + parts[p].track->getChildElementAllSubText ("Name", {}).trim()
                             + (parts[p].percussion ? " (drums)" : ""));

            lastDiagnostics.warnings.add ("Read track " + juce::String ((int) chosen + 1) + " of " + juce::String ((int) parts.size())
                                            + " (" + names.joinIntoString (", ") + ").");
        }
    }

    auto& track = destination.getTrack (0);
    std::vector<int> pitches;   // GPIF string 0 is the lowest

    if (chosen < parts.size())
    {
        const auto& from = *parts[chosen].track;
        track.name = from.getChildElementAllSubText ("Name", track.name);

        // From the staff that is read, or from the track in files that have no staves.
        const auto* owner = &from;

        if (auto* staves = from.getChildByName ("Staves"))
            if (auto* staff = staves->getFirstChildElement())
                if (property (staff, "Tuning") != nullptr)
                    owner = staff;

        if (auto* tuning = property (owner, "Tuning"))
            pitches = ids (tuning->getChildElementAllSubText ("Pitches", {}));

        if (auto* capo = property (owner, "CapoFret"))
            track.capoFret = juce::jlimit (0, 24, capo->getChildElementAllSubText ("Fret", "0").getIntValue());
    }

    if (pitches.empty())
        pitches = { 40, 45, 50, 55, 59, 64 };

    track.numStrings = juce::jlimit (1, kMaxStrings, (int) pitches.size());

    for (auto& pitch : pitches)
        pitch = juce::jlimit (0, 127, pitch);

    for (int s = 0; s < track.numStrings; ++s)
        track.tuning[(size_t) s] = pitches[(size_t) (track.numStrings - 1 - s)];

    // ---- the bars ----------------------------------------------------------------------
    const auto lengthOf = [&rhythms] (const juce::XmlElement* beat)
    {
        const auto* ref = beat->getChildByName ("Rhythm");
        const auto found = ref != nullptr ? rhythms.find (ref->getIntAttribute ("ref", -1)) : rhythms.end();

        if (found == rhythms.end())
            return 1.0;

        const auto* rhythm = found->second;
        const auto value = rhythm->getChildElementAllSubText ("NoteValue", "Quarter").trim();
        double length = 1.0;

        for (const auto& [name, quarters] : { std::pair { "Long", 16.0 }, { "DoubleWhole", 8.0 }, { "Whole", 4.0 }, { "Half", 2.0 },
                                              { "Eighth", 0.5 }, { "16th", 0.25 }, { "32nd", 0.125 }, { "64th", 0.0625 },
                                              { "128th", 0.03125 }, { "256th", 0.015625 } })
            if (value == name)
                length = quarters;

        if (auto* dot = rhythm->getChildByName ("AugmentationDot"))
            length *= 2.0 - std::pow (0.5, juce::jlimit (0, 4, dot->getIntAttribute ("count", 0)));

        for (const auto* name : { "PrimaryTuplet", "SecondaryTuplet" })
            if (auto* tuplet = rhythm->getChildByName (name))
                length *= (double) juce::jlimit (1, 64, tuplet->getIntAttribute ("den", 1))
                            / (double) juce::jlimit (1, 64, tuplet->getIntAttribute ("num", 1));

        return length;
    };

    struct Read
    {
        double start = 0.0, end = 0.0;
        int stringIndex = 0, fret = 0, midi = 60;
        bool legatoOrigin = false, legatoTarget = false;
        std::vector<ScoreTechnique> techniques;
    };

    std::vector<Read> found;
    constexpr size_t kMaxNotes = 200000;   // a small file can name one bar any number of times
    std::map<std::pair<size_t, int>, size_t> lastOn;   // by voice and string, for ties
    double barStart = 0.0;
    bool metreChanges = false, stoppedEarly = false;

    const auto enabled = [&property] (const juce::XmlElement* owner, const char* name) { return property (owner, name) != nullptr; };
    const auto numberOf = [&property] (const juce::XmlElement* owner, const char* name)
    {
        const auto* p = property (owner, name);
        const double value = p != nullptr ? p->getChildElementAllSubText ("Float", "0").getDoubleValue() / 50.0 : 0.0;
        return std::isfinite (value) ? juce::jlimit (-24.0, 24.0, value) : 0.0;
    };

    // What is said where a note is left, so on the last of its tied parts.
    const auto readEnding = [&] (const juce::XmlElement* note, Read& to)
    {
        using Type = ScoreTechnique::Type;

        if (enabled (note, "HopoOrigin"))
            (earlyLuthier ? to.legatoTarget : to.legatoOrigin) = true;

        if (auto* slide = property (note, "Slide"))
        {
            const int flags = slide->getChildElementAllSubText ("Flags", "0").getIntValue();

            const auto add = [&] (int bit, Type type, int value)
            {
                if ((flags & bit) != 0)
                    to.techniques.push_back ({ type, (double) juce::jlimit (0, 36, value) });
            };

            if (earlyLuthier)
            {
                const Type types[] = { Type::slideUp, Type::slideDown, Type::slideLegato, Type::slideShift, Type::slideIn, Type::slideOut };

                for (int i = 0; i < 6; ++i)
                    if ((flags & (1 << i)) != 0)
                        to.techniques.push_back ({ types[i] });
            }
            else
            {
                add (gpShift, Type::slideShift, to.fret);         // the fret it lands on is filled in below
                add (gpLegato, Type::slideLegato, to.fret);
                add (gpOutDown, Type::slideDown, to.fret - 5);
                add (gpOutUp, Type::slideUp, to.fret + 5);
                add (gpInFromBelow, Type::slideIn, 0);
                add (gpInFromAbove, Type::slideIn, to.fret + 3);
            }
        }
    };

    if (auto* masterBars = root->getChildByName ("MasterBars"))
    {
        bool firstBar = true;

        for (auto* masterBar : masterBars->getChildWithTagNameIterator ("MasterBar"))
        {
            const auto time = timeOf (*masterBar);
            const double barBeats = time.first * 4.0 / time.second;
            metreChanges = metreChanges || time != std::pair { numerator, denominator };
            const auto barVoices = voicesOf (barOf (ids (masterBar->getChildElementAllSubText ("Bars", {})), chosen));

            // A pickup ends on the first bar line rather than starting the first bar.
            double pickupRest = 0.0;

            if (std::exchange (firstBar, false) && masterTrack != nullptr && masterTrack->getChildByName ("Anacrusis") != nullptr)
            {
                double content = 0.0;

                for (const auto* voice : barVoices)
                {
                    double sum = 0.0;

                    if (voice != nullptr)
                        for (const int id : ids (voice->getChildElementAllSubText ("Beats", {})))
                            if (beats.count (id) > 0 && beats.at (id)->getChildByName ("GraceNotes") == nullptr)
                                sum += lengthOf (beats.at (id));

                    content = juce::jmax (content, sum);
                }

                pickupRest = juce::jlimit (0.0, barBeats, barBeats - content);
            }

            for (size_t v = 0; v < barVoices.size(); ++v)
            {
                if (barVoices[v] == nullptr)
                    continue;

                double position = barStart + pickupRest;
                double graceBeats = 0.0;

                for (const int beatIdNumber : ids (barVoices[v]->getChildElementAllSubText ("Beats", {})))
                {
                    if (beats.count (beatIdNumber) == 0)
                        continue;

                    if (found.size() >= kMaxNotes)
                    {
                        stoppedEarly = true;
                        break;
                    }

                    const auto* beat = beats.at (beatIdNumber);
                    const bool grace = beat->getChildByName ("GraceNotes") != nullptr;

                    // A grace note has no time of its own: as in MusicXML, it takes the
                    // first eighth of a beat of the note it leads into.
                    const double written = grace ? 0.125 : lengthOf (beat);
                    const double start = position + graceBeats;
                    const double end = grace ? start + written : position + juce::jmax (written, graceBeats + 0.0625);

                    for (const int noteIdNumber : ids (beat->getChildElementAllSubText ("Notes", {})))
                    {
                        if (notes.count (noteIdNumber) == 0)
                            continue;

                        using Type = ScoreTechnique::Type;
                        const auto* note = notes.at (noteIdNumber);
                        const auto* stringProperty = property (note, "String");
                        const auto* fretProperty = property (note, "Fret");

                        if (stringProperty == nullptr || fretProperty == nullptr)
                            continue;

                        const int gpString = juce::jlimit (0, track.numStrings - 1,
                                                           stringProperty->getChildElementAllSubText ("String", "0").getIntValue());
                        const auto key = std::pair { v, gpString };

                        // A tied note goes on; it is not struck again.
                        if (auto* tie = note->getChildByName ("Tie"); tie != nullptr && tie->getBoolAttribute ("destination"))
                            // Ends at the tie or, being shorter than the least length read, past it.
                            if (const auto open = lastOn.find (key); open != lastOn.end() && found[open->second].end > start - 1.0e-3)
                            {
                                found[open->second].end = end;
                                readEnding (note, found[open->second]);
                                continue;
                            }

                        Read r;
                        r.start = start;
                        r.end = end;
                        r.stringIndex = track.numStrings - 1 - gpString;
                        r.fret = juce::jlimit (0, 36, fretProperty->getChildElementAllSubText ("Fret", "0").getIntValue());
                        r.midi = juce::jlimit (0, 127, pitches[(size_t) gpString] + track.capoFret + r.fret);

                        // The techniques this writer (and GP7) name.
                        const auto add = [&r] (Type type, double value = 0.0) { r.techniques.push_back ({ type, value }); };

                        if (enabled (note, "BendDestinationValue"))
                        {
                            const double origin = numberOf (note, "BendOriginValue"), middle = numberOf (note, "BendMiddleValue"),
                                         last = numberOf (note, "BendDestinationValue");

                            if (juce::jmax (origin, middle) > last + 0.01)  add (Type::bendRelease, juce::jmax (origin, middle));
                            else if (origin > 0.01)                         add (Type::preBend, last);
                            else                                            add (Type::bend, last);
                        }

                        readEnding (note, r);
                        r.legatoTarget = r.legatoTarget || enabled (note, "HopoDestination");

                        for (const auto& [name, type] : { std::pair { "PalmMuted", Type::palmMute }, { "Muted", Type::deadNote },
                                                          { "Tapped", Type::tap } })
                            if (enabled (note, name))
                                add (type);

                        if (enabled (note, "Vibrato") || note->getChildByName ("Vibrato") != nullptr)
                            add (Type::vibrato);

                        if (enabled (note, "LetRing") || note->getChildByName ("LetRing") != nullptr)
                            add (Type::letRing);

                        if (note->getChildElementAllSubText ("AntiAccent", {}).trim().equalsIgnoreCase ("Normal"))
                            add (Type::ghostNote);

                        const int accents = note->getChildElementAllSubText ("Accent", "0").getIntValue();

                        if ((accents & gpStaccato) != 0)
                            add (Type::staccato);

                        if ((accents & ~gpStaccato) != 0)
                            add (Type::accent);

                        if (auto* trill = note->getChildByName ("Trill"))
                            add (Type::trill, (double) juce::jlimit (0, 36, trill->getAllSubText().getIntValue() - pitches[(size_t) gpString]));

                        if (auto* harmonic = property (note, "HarmonicType"))
                        {
                            const auto type = harmonic->getChildElementAllSubText ("HType", "Natural");

                            if (type != "NoHarmonic")
                                add (type == "Natural" ? Type::naturalHarmonic : type == "Pinch" ? Type::pinchHarmonic
                                       : type == "Tap" ? Type::tapHarmonic : Type::artificialHarmonic);
                        }

                        if (auto* stroke = property (beat, "PickStroke"))
                            add (stroke->getChildElementAllSubText ("Direction", {}) == "Up" ? Type::pickStrokeUp : Type::pickStrokeDown);

                        if (enabled (beat, "Slapped"))
                            add (Type::slap);

                        if (enabled (beat, "Popped"))
                            add (Type::pop);

                        if (enabled (beat, "WhammyBar"))
                        {
                            ScoreTechnique whammy;
                            whammy.type = Type::whammy;
                            whammy.curve = { { 0.0, numberOf (beat, "WhammyBarOriginValue") }, { 0.5, numberOf (beat, "WhammyBarMiddleValue") },
                                             { 1.0, numberOf (beat, "WhammyBarDestinationValue") } };

                            for (const auto& point : whammy.curve)
                                if (std::abs (point.second) > std::abs (whammy.value))
                                    whammy.value = point.second;

                            r.techniques.push_back (whammy);
                        }

                        lastOn[key] = found.size();
                        found.push_back (std::move (r));
                    }

                    if (grace)
                    {
                        graceBeats = juce::jmin (0.5, graceBeats + written);
                    }
                    else
                    {
                        position += written;
                        graceBeats = 0.0;
                    }
                }
            }

            barStart += barBeats;

            if (stoppedEarly)
                break;
        }
    }

    std::stable_sort (found.begin(), found.end(), [] (const Read& a, const Read& b) { return a.start < b.start; });

    {
        std::array<int, kMaxStrings> previous {};
        previous.fill (-1);

        for (size_t i = 0; i < found.size(); ++i)
        {
            auto& last = previous[(size_t) found[i].stringIndex];

            if (last >= 0)
            {
                auto& before = found[(size_t) last];
                before.end = juce::jmin (before.end, juce::jmax (before.start, found[i].start));

                for (auto& technique : before.techniques)
                    if (! earlyLuthier && (technique.type == ScoreTechnique::Type::slideShift || technique.type == ScoreTechnique::Type::slideLegato))
                        technique.value = (double) found[i].fret;
            }

            if (found[i].legatoTarget || (last >= 0 && found[(size_t) last].legatoOrigin))
                found[i].techniques.push_back ({ last >= 0 && ! earlyLuthier && found[i].fret < found[(size_t) last].fret
                                                   ? ScoreTechnique::Type::pullOff : ScoreTechnique::Type::hammerOn });

            last = (int) i;
        }
    }

    for (const auto& r : found)
    {
        destination.noteStarted (r.stringIndex, r.fret, r.midi, 440.0 * std::pow (2.0, (r.midi - 69) / 12.0), 0.8, r.start);

        for (const auto& technique : r.techniques)
            destination.addTechnique (r.stringIndex, technique);

        destination.noteEnded (r.stringIndex, r.end);
    }

    const int notesRead = (int) found.size();
    lastDiagnostics.notes = notesRead;

    if (metreChanges)
        lastDiagnostics.warnings.add ("The time signature changes during the piece; bar lines use the first one.");

    if (stoppedEarly)
        lastDiagnostics.warnings.add ("The file has more notes than can be read; the bars after them were left out.");

    destination.endCapture (barStart);

    if (notesRead == 0)
    {
        lastError = "That Guitar Pro file contains no notes Luthier can read.";
        return false;
    }

    return true;
}

} // namespace luthier
