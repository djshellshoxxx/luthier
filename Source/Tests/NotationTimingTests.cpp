/*  Where notes land when a take goes out to Guitar Pro and comes back, and when a
    MusicXML or Guitar Pro 7 file from another program comes in (notation-export 2,
    tab-import-export 8). The files here are written by hand, in the forms those
    programs write. */

#include "TestFramework.h"

#include "../Notation/GuitarProRhythm.h"
#include "../Notation/NotationExport.h"

#include <algorithm>
#include <map>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    using Type = ScoreTechnique::Type;

    struct Placed
    {
        double beat, length;
        const ScoreNote* note;
    };

    /** Every note with its beat from the start of the piece, in time order. */
    std::vector<Placed> placed (const PerformanceScore& score)
    {
        std::vector<Placed> out;
        double start = 0.0;

        for (const auto& measure : score.getTrack (0).measures)
        {
            for (const auto* n : measure.collectNotes())
                out.push_back ({ start + n->startBeat, n->durationBeats, n });

            start += measure.timeSignatureNumerator * 4.0 / measure.timeSignatureDenominator;
        }

        std::stable_sort (out.begin(), out.end(), [] (const Placed& a, const Placed& b)
        {
            return a.beat != b.beat ? a.beat < b.beat : a.note->stringIndex < b.note->stringIndex;
        });
        return out;
    }

    void checkPlaced (TestContext& ctx, const PerformanceScore& score, const std::vector<std::pair<double, double>>& want, const juce::String& what)
    {
        const auto got = placed (score);
        CHECK_MSG (got.size() == want.size(), what + ": " + juce::String ((int) got.size()) + " notes, want " + juce::String ((int) want.size()));

        for (size_t i = 0; i < juce::jmin (got.size(), want.size()); ++i)
            CHECK_MSG (std::abs (got[i].beat - want[i].first) < 1.0e-6 && std::abs (got[i].length - want[i].second) < 1.0e-6,
                       what + ", note " + juce::String ((int) i) + ": beat " + juce::String (got[i].beat, 4) + " for " + juce::String (got[i].length, 4)
                         + ", want " + juce::String (want[i].first, 4) + " for " + juce::String (want[i].second, 4));
    }

    //==============================================================================
    juce::String xmlNote (int duration, const char* extra = "")
    {
        return "<note><pitch><step>E</step><octave>3</octave></pitch><duration>" + juce::String (duration) + "</duration>"
               + extra + "<notations><technical><string>4</string><fret>2</fret></technical></notations></note>";
    }

    juce::String xmlNotes (int count, int duration)
    {
        juce::String s;
        for (int i = 0; i < count; ++i)
            s << xmlNote (duration);
        return s;
    }

    juce::String musicXml (const juce::String& measures)
    {
        return "<?xml version=\"1.0\"?><score-partwise version=\"3.1\"><part-list><score-part id=\"P1\"><part-name>G</part-name>"
               "</score-part></part-list><part id=\"P1\">" + measures + "</part></score-partwise>";
    }

    juce::String time (int beats, int type)
    {
        return "<time><beats>" + juce::String (beats) + "</beats><beat-type>" + juce::String (type) + "</beat-type></time>";
    }

    //==============================================================================
    /** A Guitar Pro 7 file of one-note beats. */
    struct Gpif
    {
        juce::String masterBars, bars, voices, beats, notes, rhythms, master { "<MasterTrack><Tracks>0</Tracks></MasterTrack>" };
        juce::String tracks { track (0, "Guitar", "", "") };
        int barCount = 0, beatCount = 0;

        static juce::String track (int id, const char* name, const juce::String& extra, const juce::String& staffExtra)
        {
            return "<Track id=\"" + juce::String (id) + "\"><Name>" + name + "</Name>" + extra
                   + "<Staves><Staff><Properties><Property name=\"Tuning\"><Pitches>40 45 50 55 59 64</Pitches></Property>"
                   + staffExtra + "</Properties></Staff></Staves></Track>";
        }

        struct Beat { const char* value; const char* rhythm; int fret; const char* note; const char* beat; };   // fret < 0 is a rest

        int bar (const std::vector<Beat>& content)
        {
            juce::String list;

            for (const auto& b : content)
            {
                const auto id = juce::String (beatCount++);
                list << (list.isEmpty() ? "" : " ") << id;
                rhythms << "<Rhythm id=\"" << id << "\"><NoteValue>" << b.value << "</NoteValue>" << b.rhythm << "</Rhythm>";
                beats << "<Beat id=\"" << id << "\"><Rhythm ref=\"" << id << "\"/>" << b.beat;

                if (b.fret >= 0)
                {
                    beats << "<Notes>" << id << "</Notes>";
                    notes << "<Note id=\"" << id << "\">" << b.note << "<Properties><Property name=\"String\"><String>2</String></Property>"
                          << "<Property name=\"Fret\"><Fret>" << b.fret << "</Fret></Property></Properties></Note>";
                }

                beats << "</Beat>";
            }

            const auto id = juce::String (barCount);
            bars << "<Bar id=\"" << id << "\"><Voices>" << id << " -1 -1 -1</Voices></Bar>";
            voices << "<Voice id=\"" << id << "\"><Beats>" << list << "</Beats></Voice>";
            return barCount++;
        }

        void masterBar (const char* metre, const juce::String& barIds)
        {
            masterBars << "<MasterBar><Time>" << metre << "</Time><Bars>" << barIds << "</Bars></MasterBar>";
        }

        juce::String text() const
        {
            return "<?xml version=\"1.0\"?><GPIF><GPVersion>7.6.0</GPVersion><Score><Title>T</Title></Score>" + master + "<Tracks>" + tracks
                   + "</Tracks><MasterBars>" + masterBars + "</MasterBars><Bars>" + bars + "</Bars><Voices>" + voices + "</Voices><Beats>"
                   + beats + "</Beats><Notes>" + notes + "</Notes><Rhythms>" + rhythms + "</Rhythms></GPIF>";
        }
    };

    constexpr const char* kTriplet = "<PrimaryTuplet num=\"3\" den=\"2\"/>";

    struct Played { int string, fret; double start, end; std::vector<ScoreTechnique> techniques; };

    void capture (PerformanceScore& score, const std::vector<Played>& notes, double length, int beats = 4, int type = 4)
    {
        score.beginCapture (100.0, beats, type);

        for (const auto& n : notes)
        {
            score.noteStarted (n.string, n.fret, score.getTrack (0).tuning[(size_t) n.string] + n.fret, 440.0, 0.8, n.start);

            for (const auto& t : n.techniques)
                score.addTechnique (n.string, t);

            score.noteEnded (n.string, n.end);
        }

        score.endCapture (length);
    }

    /** Out as Guitar Pro and in again. Every bar must hold exactly its own time. */
    void thereAndBack (TestContext& ctx, const PerformanceScore& score, PerformanceScore& back)
    {
        NotationExporter exporter;
        NotationImporter importer;
        const auto xml = exporter.renderGuitarProXml (score);
        CHECK_MSG (importer.readGpif (xml, back), importer.getLastError());
    }
}

//==============================================================================
//  MusicXML
//==============================================================================
/*  A key change says nothing of <divisions>, and does not change them. */
LUTHIER_TEST (NotationTiming, aKeyChangeKeepsTheMusicXmlRhythm)
{
    NotationImporter importer;
    PerformanceScore score;
    CHECK (importer.readMusicXml (musicXml ("<measure number=\"1\"><attributes><divisions>2</divisions>" + time (4, 4) + "</attributes>" + xmlNotes (4, 2) + "</measure>"
                                            "<measure number=\"2\"><attributes><key><fifths>1</fifths></key></attributes>" + xmlNotes (4, 2) + "</measure>"
                                            "<measure number=\"3\">" + xmlNotes (2, 4) + "</measure>"), score));
    checkPlaced (ctx, score, { { 0, 1 }, { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 1 }, { 5, 1 }, { 6, 1 }, { 7, 1 }, { 8, 2 }, { 10, 2 } }, "key change");
}

LUTHIER_TEST (NotationTiming, aMetreChangeMovesNoMusicXmlBar)
{
    NotationImporter importer;
    PerformanceScore score;
    CHECK (importer.readMusicXml (musicXml ("<measure number=\"1\"><attributes><divisions>1</divisions>" + time (4, 4) + "</attributes>" + xmlNotes (4, 1) + "</measure>"
                                            "<measure number=\"2\"><attributes>" + time (3, 4) + "</attributes>" + xmlNotes (3, 1) + "</measure>"
                                            "<measure number=\"3\">" + xmlNotes (1, 3) + "</measure>"
                                            "<measure number=\"4\"><attributes>" + time (4, 4) + "</attributes>" + xmlNotes (4, 1) + "</measure>"
                                            "<measure number=\"5\">" + xmlNotes (1, 4) + "</measure>"), score));
    checkPlaced (ctx, score, { { 0, 1 }, { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 1 }, { 5, 1 }, { 6, 1 }, { 7, 3 }, { 10, 1 }, { 11, 1 }, { 12, 1 }, { 13, 1 }, { 14, 4 } }, "metre change");
    CHECK (importer.getLastDiagnostics().warnings.joinIntoString (" ").contains ("time signature changes"));
}

/*  The pickup ends on the first bar line, so the bars after it line up. */
LUTHIER_TEST (NotationTiming, aMusicXmlPickupLeadsIntoTheFirstBar)
{
    NotationImporter importer;
    PerformanceScore score;
    CHECK (importer.readMusicXml (musicXml ("<measure number=\"0\" implicit=\"yes\"><attributes><divisions>2</divisions>" + time (4, 4) + "</attributes>" + xmlNotes (1, 2) + "</measure>"
                                            "<measure number=\"1\">" + xmlNotes (4, 2) + "</measure><measure number=\"2\">" + xmlNotes (1, 8) + "</measure>"), score));
    checkPlaced (ctx, score, { { 3, 1 }, { 4, 1 }, { 5, 1 }, { 6, 1 }, { 7, 1 }, { 8, 4 } }, "pickup");
}

LUTHIER_TEST (NotationTiming, musicXmlAttributesHoldFromWhereTheyStand)
{
    NotationImporter importer;
    PerformanceScore score;
    CHECK (importer.readMusicXml (musicXml ("<measure number=\"1\"><attributes><divisions>1</divisions>" + time (4, 4) + "</attributes>" + xmlNotes (2, 1)
                                            + "<attributes><divisions>4</divisions></attributes>" + xmlNotes (2, 4) + "</measure>"
                                            "<measure number=\"2\">" + xmlNotes (2, 8) + "</measure>"), score));
    checkPlaced (ctx, score, { { 0, 1 }, { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 2 }, { 6, 2 } }, "attributes inside a bar");
}

/*  A take's note may ring past its bar line, and comes back where it was played. */
LUTHIER_TEST (NotationTiming, aNoteOverTheBarLineMovesNoMusicXmlBar)
{
    PerformanceScore score, back;
    capture (score, { { 2, 5, 3.0, 5.5, {} }, { 1, 3, 6.0, 8.0, {} }, { 1, 5, 8.0, 9.0, {} } }, 12.0);
    NotationExporter exporter;
    NotationImporter importer;
    CHECK (importer.readMusicXml (exporter.renderMusicXml (score), back));
    checkPlaced (ctx, back, { { 3, 2.5 }, { 6, 2 }, { 8, 1 } }, "over the bar line");
}

/*  MusicXML has no positions: a voice that adds up to more than its bar moves every note
    after it, and MuseScore calls the file corrupt. */
LUTHIER_TEST (NotationTiming, everyMusicXmlVoiceFillsItsBar)
{
    using Type = ScoreTechnique::Type;
    std::vector<Played> ringing, chords;

    // Struck one after another and left to ring, over each other and over the bar line.
    for (int i = 0; i < 20; ++i)
        ringing.push_back ({ i % 6, 2 + i / 6, i * 0.4, i * 0.4 + 1.7, {} });

    for (int i = 0; i < 3; ++i)
        for (int s = 0; s < 4; ++s)
            chords.push_back ({ s, 2, i * 2.5, i * 2.5 + 2.5 - 0.3 * s, { { s == 0 ? Type::letRing : Type::palmMute, 0.0 } } });

    for (const auto* take : { &ringing, &chords })
    {
        PerformanceScore score, back;
        capture (score, *take, 12.0);
        const auto xml = NotationExporter().renderMusicXml (score);
        const auto root = juce::parseXML (xml);
        CHECK (root != nullptr);

        for (auto* measure : root->getChildByName ("part")->getChildWithTagNameIterator ("measure"))
        {
            std::map<int, int> filled;
            int at = 0;

            for (auto* element : measure->getChildIterator())
            {
                const int length = element->getChildElementAllSubText ("duration", "0").getIntValue();

                if (element->hasTagName ("backup"))
                    at -= length;
                else if (element->hasTagName ("note") && element->getChildByName ("chord") == nullptr)
                    filled[element->getChildElementAllSubText ("voice", "0").getIntValue()] = at += length;
            }

            CHECK (! filled.empty());

            for (const auto& [voice, length] : filled)
                CHECK_MSG (length == 4 * 480, "bar " + measure->getStringAttribute ("number") + ", voice " + juce::String (voice)
                                                + " holds " + juce::String (length / 480.0, 3) + " beats of 4");
        }

        NotationImporter importer;
        CHECK_MSG (importer.readMusicXml (xml, back), importer.getLastError());
        const auto got = placed (back);
        CHECK_MSG (got.size() == take->size(), juce::String ((int) got.size()) + " notes back of " + juce::String ((int) take->size()));

        for (const auto& want : *take)
            CHECK_MSG (std::any_of (got.begin(), got.end(), [&want] (const Placed& p)
                       {
                           return p.note->stringIndex == want.string && p.note->fret == want.fret && std::abs (p.beat - want.start) <= 1.0 / 96.0 + 1.0e-9
                                    && std::all_of (want.techniques.begin(), want.techniques.end(), [&p] (const ScoreTechnique& t) { return p.note->hasTechnique (t.type); });
                       }),
                       "string " + juce::String (want.string) + " fret " + juce::String (want.fret) + " at " + juce::String (want.start, 3) + " is lost or moved");
    }
}

/*  A triplet is named as one: a reader that goes by <type> has nothing else. */
LUTHIER_TEST (NotationTiming, musicXmlNamesItsTriplets)
{
    PerformanceScore score;
    capture (score, { { 2, 5, 0.0, 1.0 / 3.0, {} }, { 2, 7, 2.0 / 3.0, 1.0, {} }, { 2, 5, 1.0, 2.5, {} } }, 4.0);
    const auto xml = NotationExporter().renderMusicXml (score);
    int squeezed = 0;

    if (const auto root = juce::parseXML (xml))
        for (auto* note : root->getChildByName ("part")->getChildByName ("measure")->getChildWithTagNameIterator ("note"))
            if (note->getChildByName ("time-modification") != nullptr)
            {
                CHECK (note->getChildElementAllSubText ("type", {}) == "eighth");
                CHECK (note->getChildElementAllSubText ("duration", {}).getIntValue() == 160);
                ++squeezed;
            }

    CHECK_MSG (squeezed == 3, juce::String (squeezed) + " triplets, two notes and the rest between them were expected");   // of 480 to the beat
    CHECK (xml.contains ("<type>quarter</type>\n        <dot/>"));
}

//==============================================================================
//  Guitar Pro: lengths
//==============================================================================
LUTHIER_TEST (NotationTiming, everyLengthIsWrittenExactly)
{
    for (int ticks = 1; ticks <= 1000; ++ticks)
    {
        int sum = 0;
        const auto lengths = GuitarProRhythm::split (ticks);

        for (const auto& l : lengths)
            sum += l.ticks;

        CHECK_MSG (sum == ticks, juce::String (ticks) + " ticks came out as " + juce::String (sum));
        CHECK_MSG (ticks > 336 || lengths.size() <= 4, juce::String (ticks) + " ticks took " + juce::String ((int) lengths.size()) + " notes");
    }

    CHECK (GuitarProRhythm::split (0).empty());
    CHECK (GuitarProRhythm::split (-5).empty());

    // What a player would write, for the lengths that have a name.
    const auto one = [] (int ticks) { const auto l = GuitarProRhythm::split (ticks); return l.size() == 1 ? l[0] : GuitarProLength {}; };
    CHECK (juce::String (one (48).name) == "Quarter" && one (48).dots == 0 && ! one (48).triplet);
    CHECK (juce::String (one (72).name) == "Quarter" && one (72).dots == 1);
    CHECK (juce::String (one (24).name) == "Eighth" && ! one (24).triplet);
    CHECK (juce::String (one (16).name) == "Eighth" && one (16).triplet);
    CHECK (juce::String (one (32).name) == "Quarter" && one (32).triplet);
}

/*  Every bar holds exactly its metre, in every voice that has notes. */
LUTHIER_TEST (NotationTiming, everyGuitarProBarIsFull)
{
    PerformanceScore score;
    std::vector<Played> notes;
    juce::Random random (7);
    double at = 0.0;

    for (int i = 0; i < 120; ++i)
    {
        const double length = 0.05 + random.nextDouble() * 2.5;
        notes.push_back ({ random.nextInt (6), random.nextInt (12), at, at + length, {} });
        at += 0.03 + random.nextDouble() * 0.9;
    }

    capture (score, notes, at + 4.0, 7, 8);
    const auto xml = juce::parseXML (NotationExporter().renderGuitarProXml (score));
    CHECK (xml != nullptr);

    if (xml == nullptr)
        return;

    std::map<int, double> rhythm;
    std::map<int, const juce::XmlElement*> beat;

    for (auto* r : xml->getChildByName ("Rhythms")->getChildIterator())
    {
        double quarters = 0.0;

        for (const auto& [name, value] : { std::pair { "Whole", 4.0 }, { "Half", 2.0 }, { "Quarter", 1.0 }, { "Eighth", 0.5 }, { "16th", 0.25 },
                                           { "32nd", 0.125 }, { "64th", 0.0625 }, { "128th", 0.03125 } })
            if (r->getChildElementAllSubText ("NoteValue", {}) == name)
                quarters = value;

        if (auto* dot = r->getChildByName ("AugmentationDot"))
            quarters *= dot->getIntAttribute ("count") == 2 ? 1.75 : 1.5;

        if (auto* tuplet = r->getChildByName ("PrimaryTuplet"))
            quarters *= tuplet->getDoubleAttribute ("den") / tuplet->getDoubleAttribute ("num");

        rhythm[r->getIntAttribute ("id")] = quarters;
    }

    for (auto* b : xml->getChildByName ("Beats")->getChildIterator())
        beat[b->getIntAttribute ("id")] = b;

    int voices = 0;

    for (auto* v : xml->getChildByName ("Voices")->getChildIterator())
    {
        double sum = 0.0;

        for (const auto& id : juce::StringArray::fromTokens (v->getChildElementAllSubText ("Beats", {}), " ", ""))
            sum += rhythm[beat[id.getIntValue()]->getChildByName ("Rhythm")->getIntAttribute ("ref")];

        CHECK_MSG (std::abs (sum - 3.5) < 1.0e-9, "voice " + juce::String (voices) + " holds " + juce::String (sum, 4) + " beats of 3.5");
        ++voices;
    }

    CHECK (voices > 30);
}

//==============================================================================
//  Guitar Pro: there and back
//==============================================================================
LUTHIER_TEST (NotationTiming, tripletsAndLooseTakesSurviveGuitarPro)
{
    std::vector<Played> triplets, loose, dense;

    for (int i = 0; i < 12; ++i)
        triplets.push_back ({ i % 6, 3, i / 3.0, (i + 1) / 3.0, {} });

    for (const double at : { 0.0, 0.47, 1.02, 2.31, 3.996, 5.13, 6.7, 7.98 })
        loose.push_back ({ (int) loose.size() % 6, 5, at, at + 0.44, {} });

    // Six strings struck one after another and left to ring: more at once than Guitar
    // Pro has voices for, and every one of them kept.
    for (int i = 0; i < 24; ++i)
        dense.push_back ({ i % 6, 2 + i / 6, i * 0.25, i * 0.25 + 1.5, {} });

    for (const auto* take : { &triplets, &loose, &dense })
    {
        PerformanceScore score, back;
        capture (score, *take, 8.0);
        thereAndBack (ctx, score, back);
        const auto got = placed (back);
        CHECK_MSG (got.size() == take->size(), juce::String ((int) got.size()) + " notes back of " + juce::String ((int) take->size()));

        for (const auto& want : *take)
            CHECK_MSG (std::any_of (got.begin(), got.end(), [&want] (const Placed& p)
                       {
                           return p.note->stringIndex == want.string && p.note->fret == want.fret && std::abs (p.beat - want.start) <= 1.0 / 96.0 + 1.0e-9;
                       }),
                       "the note at beat " + juce::String (want.start, 3) + " on string " + juce::String (want.string) + " is lost or moved");
    }
}

LUTHIER_TEST (NotationTiming, aNoteOverTheBarLineIsTiedInGuitarPro)
{
    PerformanceScore score, back;
    capture (score, { { 2, 5, 3.0, 9.5, { { Type::vibrato }, { Type::slideShift, 7.0 } } }, { 2, 7, 10.0, 11.0, {} } }, 12.0);
    thereAndBack (ctx, score, back);
    checkPlaced (ctx, back, { { 3, 6.5 }, { 10, 1 } }, "tied over two bar lines");

    if (const auto got = placed (back); got.size() == 2)
    {
        CHECK (got[0].note->hasTechnique (Type::vibrato));
        CHECK (got[0].note->hasTechnique (Type::slideShift) && got[0].note->techniques.size() == 2);
    }
}

LUTHIER_TEST (NotationTiming, techniquesSurviveGuitarPro)
{
    const std::vector<ScoreTechnique> all { { Type::bend, 1.0 }, { Type::bendRelease, 2.0 }, { Type::preBend, 1.5 }, { Type::slideUp }, { Type::slideDown },
                                            { Type::slideLegato, 9.0 }, { Type::slideShift, 9.0 }, { Type::slideIn }, { Type::palmMute }, { Type::deadNote },
                                            { Type::naturalHarmonic }, { Type::pinchHarmonic }, { Type::artificialHarmonic }, { Type::tapHarmonic },
                                            { Type::tap }, { Type::vibrato }, { Type::trill, 9.0 }, { Type::whammy, -2.0 }, { Type::ghostNote },
                                            { Type::accent }, { Type::staccato }, { Type::letRing }, { Type::pickStrokeUp }, { Type::pickStrokeDown },
                                            { Type::slap }, { Type::pop }, { Type::hammerOn }, { Type::pullOff } };

    for (const auto& technique : all)
    {
        // The hammer-on comes from a fret below, the pull-off from one above.
        PerformanceScore score, back;
        capture (score, { { 1, technique.type == Type::pullOff ? 9 : 5, 0.0, 1.0, {} }, { 1, 7, 1.0, 2.0, { technique } }, { 1, 9, 2.0, 3.0, {} } }, 4.0);
        thereAndBack (ctx, score, back);
        const auto got = placed (back);
        const juce::String name (getTechniqueName (technique.type));
        CHECK_MSG (got.size() == 3, name + " changed the number of notes");

        if (got.size() != 3)
            continue;

        const auto* found = got[1].note->findTechnique (technique.type);
        CHECK_MSG (found != nullptr, name + " is lost");
        CHECK_MSG (found == nullptr || technique.value == 0.0 || std::abs (found->value - technique.value) < 1.0e-6,
                   name + " came back as " + juce::String (found != nullptr ? found->value : 0.0, 2) + ", was " + juce::String (technique.value, 2));
        CHECK_MSG (got[1].note->techniques.size() == 1 && got[0].note->techniques.empty() && got[2].note->techniques.empty(),
                   name + " brought others with it");
    }
}

LUTHIER_TEST (NotationTiming, aCapoSurvivesGuitarPro)
{
    PerformanceScore score, back;
    score.getTrack (0).capoFret = 2;
    score.beginCapture (100.0, 4, 4);
    score.noteStarted (2, 3, 55 + 2 + 3, 440.0, 0.8, 0.0);
    score.noteEnded (2, 1.0);
    score.endCapture (4.0);
    score.getTrack (0).capoFret = 2;
    thereAndBack (ctx, score, back);
    const auto got = placed (back);
    CHECK (back.getTrack (0).capoFret == 2);
    CHECK_MSG (got.size() == 1 && got[0].note->midiNote == 60 && got[0].note->fret == 3,
               "read as MIDI note " + juce::String (got.empty() ? -1 : got[0].note->midiNote));
}

//==============================================================================
//  Guitar Pro 7 files from elsewhere
//==============================================================================
LUTHIER_TEST (NotationTiming, guitarProTupletsTiesAndGraceNotesKeepTime)
{
    Gpif gp;
    gp.masterBar ("4/4", juce::String (gp.bar ({ { "Eighth", kTriplet, 5, "", "" }, { "Eighth", kTriplet, 6, "", "" }, { "Eighth", kTriplet, 7, "", "" },
                                                 { "16th", "", 4, "", "<GraceNotes>BeforeBeat</GraceNotes>" },
                                                 { "Quarter", "<AugmentationDot count=\"1\"/>", 5, "", "" }, { "Eighth", "", -1, "", "" },
                                                 { "Quarter", "", 7, "<Tie origin=\"true\" destination=\"false\"/>", "" } })));
    gp.masterBar ("4/4", juce::String (gp.bar ({ { "Half", "", 7, "<Tie origin=\"false\" destination=\"true\"/>", "" }, { "Half", "", 3, "", "" } })));

    NotationImporter importer;
    PerformanceScore score;
    CHECK_MSG (importer.readGpif (gp.text(), score), importer.getLastError());
    const double third = 1.0 / 3.0;
    checkPlaced (ctx, score, { { 0, third }, { third, third }, { 2 * third, third }, { 1, 0.125 }, { 1.125, 1.375 }, { 3, 3 }, { 6, 2 } }, "tuplets, ties and a grace note");
}

LUTHIER_TEST (NotationTiming, guitarProReadsTheGuitarNotTheDrums)
{
    Gpif gp;
    gp.master = "<MasterTrack><Tracks>0 1 2</Tracks><Automations><Automation><Type>Tempo</Type><Bar>0</Bar><Position>0</Position>"
                "<Value>70 3</Value></Automation></Automations></MasterTrack>";
    // Drums, a piano on two staves with nothing in it, then the guitar with its capo.
    gp.tracks = Gpif::track (0, "Drums", "<InstrumentSet><Type>drumKit</Type></InstrumentSet>", "")
                  + "<Track id=\"1\"><Name>Piano</Name><Staves><Staff/><Staff/></Staves></Track>"
                  + Gpif::track (2, "Lead", "", "<Property name=\"CapoFret\"><Fret>2</Fret></Property>");
    const int drums = gp.bar ({ { "Quarter", "", 1, "", "" }, { "Quarter", "", 1, "", "" } });
    const int right = gp.bar ({ { "Whole", "", -1, "", "" } }), left = gp.bar ({ { "Whole", "", -1, "", "" } });
    const int guitar = gp.bar ({ { "Half", "", 5, "", "" }, { "Half", "", 7, "", "" } });
    gp.masterBar ("4/4", juce::String (drums) + " " + juce::String (right) + " " + juce::String (left) + " " + juce::String (guitar));

    NotationImporter importer;
    PerformanceScore score;
    CHECK_MSG (importer.readGpif (gp.text(), score), importer.getLastError());
    checkPlaced (ctx, score, { { 0, 2 }, { 2, 2 } }, "third track");
    const auto got = placed (score);
    CHECK (got.size() == 2 && got[0].note->fret == 5 && got[0].note->midiNote == 50 + 2 + 5);
    CHECK (score.getTrack (0).name == "Lead");
    CHECK_NEAR (score.getMeta().tempoBpm, 105.0, 1.0e-6);   // 70 dotted quarters a minute
    CHECK (importer.getLastDiagnostics().warnings.joinIntoString (" ").contains ("Read track 3 of 3"));

    // Nothing but drums is said so, not read as a guitar.
    Gpif only;
    only.tracks = gp.tracks.upToFirstOccurrenceOf ("<Track id=\"1\">", false, false);
    only.masterBar ("4/4", juce::String (only.bar ({ { "Quarter", "", 1, "", "" } })));
    CHECK (! importer.readGpif (only.text(), score));
    CHECK (importer.getLastError().isNotEmpty());
}

LUTHIER_TEST (NotationTiming, aGuitarProPickupLeadsIntoTheFirstBar)
{
    Gpif gp;
    gp.master = "<MasterTrack><Tracks>0</Tracks><Anacrusis/></MasterTrack>";
    gp.masterBar ("4/4", juce::String (gp.bar ({ { "Quarter", "", 1, "", "" } })));
    gp.masterBar ("4/4", juce::String (gp.bar ({ { "Whole", "", 3, "", "" } })));
    gp.masterBar ("3/4", juce::String (gp.bar ({ { "Half", "<AugmentationDot count=\"1\"/>", 3, "", "" } })));
    gp.masterBar ("4/4", juce::String (gp.bar ({ { "Whole", "", 3, "", "" } })));

    NotationImporter importer;
    PerformanceScore score;
    CHECK_MSG (importer.readGpif (gp.text(), score), importer.getLastError());
    checkPlaced (ctx, score, { { 3, 1 }, { 4, 4 }, { 8, 3 }, { 11, 4 } }, "pickup and a bar of three");
    CHECK (importer.getLastDiagnostics().warnings.joinIntoString (" ").contains ("time signature changes"));
}

/*  Files this program wrote before it kept a master track say hammer-on and slide in
    their own way, and still open as they did. */
LUTHIER_TEST (NotationTiming, earlierLuthierGuitarProFilesStillOpen)
{
    Gpif gp;
    gp.master = {};
    gp.masterBar ("4/4", juce::String (gp.bar ({ { "Quarter", "", 5, "", "" }, { "Quarter", "", 7, "", "" }, { "Half", "", 9, "", "" } })));
    auto text = gp.text().replace ("<Title>T</Title>", "<Title>T</Title><Tempo>90.0</Tempo>");
    text = text.replace ("<Fret>7</Fret></Property>", "<Fret>7</Fret></Property><Property name=\"HopoOrigin\"><Enable/></Property>");
    text = text.replace ("<Fret>9</Fret></Property>", "<Fret>9</Fret></Property><Property name=\"Slide\"><Flags>4</Flags></Property>");

    NotationImporter importer;
    PerformanceScore score;
    CHECK_MSG (importer.readGpif (text, score), importer.getLastError());
    const auto got = placed (score);
    CHECK_NEAR (score.getMeta().tempoBpm, 90.0, 1.0e-6);
    CHECK (got.size() == 3 && got[0].note->techniques.empty() && got[1].note->hasTechnique (Type::hammerOn)
             && got[2].note->hasTechnique (Type::slideLegato) && got[2].note->techniques.size() == 1);
}

/*  One bar named a hundred thousand times over is not worth all the memory there is. */
LUTHIER_TEST (NotationTiming, aGuitarProFileThatRepeatsOneBarForEverStops)
{
    Gpif gp;
    std::vector<Gpif::Beat> beats (64, { "64th", "", 5, "", "" });
    const auto id = juce::String (gp.bar (beats));

    for (int i = 0; i < 4000; ++i)
        gp.masterBar ("4/4", id);

    NotationImporter importer;
    PerformanceScore score;
    CHECK (importer.readGpif (gp.text(), score));
    CHECK (score.getTotalNoteCount() <= 201000);
    CHECK (importer.getLastDiagnostics().warnings.joinIntoString (" ").contains ("more notes than can be read"));
}

//==============================================================================
//  MIDI
//==============================================================================
/*  The same note again and again in triplets: a reader that takes events as they stand
    in the file must find every end before the start that follows it. */
LUTHIER_TEST (NotationTiming, midiEndsANoteBeforeItIsStruckAgain)
{
    PerformanceScore score;
    std::vector<Played> notes;

    for (int i = 0; i < 240; ++i)
        notes.push_back ({ 2, 5, i / 3.0, i / 3.0 + 1.0 / 3.0, {} });

    capture (score, notes, 80.0);
    const auto file = juce::File::createTempFile (".mid");
    NotationExporter exporter;
    CHECK_MSG (exporter.write (score, NotationFormat::midi, file), exporter.getLastError());

    juce::FileInputStream in (file);
    juce::MidiFile midi;
    CHECK (in.openedOk() && midi.readFrom (in, false));   // as written: without JUCE's own pairing
    int starts = 0, wrong = 0;

    for (int t = 0; t < midi.getNumTracks(); ++t)
    {
        bool sounding = false;

        for (const auto* e : *midi.getTrack (t))
        {
            if (e->message.isNoteOn())
            {
                wrong += sounding ? 1 : 0;
                sounding = true;
                ++starts;
            }
            else if (e->message.isNoteOff())
            {
                sounding = false;
            }
        }
    }

    CHECK_MSG (starts == 240, juce::String (starts) + " notes in the file");
    CHECK_MSG (wrong == 0, juce::String (wrong) + " notes are struck before the last one has ended");
    file.deleteFile();
}
