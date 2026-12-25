#include "TestFramework.h"
#include "../PluginProcessor.h"
#include "../Support/ThreadProbe.h"
#include <thread>

using namespace luthier;
using namespace luthier::tests;

LUTHIER_TEST (HostLatencyThread, audioPublishesButOnlyControlNotifiesHost)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (48000.0, 64);
    struct Listener final : juce::AudioProcessorListener
    {
        std::atomic<int> audioNotifications {0}, controlNotifications {0};
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& detail) override
        {
            if (detail.latencyChanged)
                (ThreadProbe::isMarkedAudioThread ? audioNotifications : controlNotifications).fetch_add (1);
        }
    } listener;
    processor.addListener (&listener);
    int changed = 0;
    for (int factor : {1, 2, 4, 8})
    {
        const int before = processor.getLatencySamples();
        processor.getEngine().getAmpEngine().setOversamplingFactor (factor);
        std::thread audio ([&]
        {
            juce::AudioBuffer<float> buffer (2, 64);
            juce::MidiBuffer midi;
            buffer.clear();
            ThreadProbe::markAsAudioThread();
            processor.processBlock (buffer, midi);
            ThreadProbe::markAsAudioThread (false);
        });
        audio.join();
        const int expected = processor.getEngine().getLatencySamples();
        if (expected != before)
        {
            ++changed;
            CHECK (processor.getLatencySamples() == before);
        }
        CHECK (listener.audioNotifications.load() == 0);
        // Synchronously service the existing message-thread timer after it is
        // due; no custom notification path or private callback seam is used.
        for (int attempt = 0; attempt < 20 && processor.getLatencySamples() != expected; ++attempt)
        {
            juce::Thread::sleep (25);
            juce::Timer::callPendingTimersSynchronously();
        }
        CHECK (processor.getLatencySamples() == expected);
        CHECK (processor.getRouting().getLatencyReport().mainOut == expected);
    }
    processor.removeListener (&listener);
    CHECK (changed >= 2);
    CHECK (listener.controlNotifications.load() >= 2);
}

LUTHIER_TEST (HostLatencyThread, timerNotifiesTheHostFromThePublishedAudioSnapshot)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (48000.0, 64);
    auto& routing = processor.getRouting();
    auto published = routing.getLatencyReport();
    const int engineLatency = published.mainOut;

    // Publish a distinct completed-slice result before servicing the message
    // timer. It must consume that report without re-reading the live DSP.
    published.mainOut += 64;
    routing.setLatencyReport (published);
    for (int i = 0; i < 20 && processor.getLatencySamples() != published.mainOut; ++i)
    {
        juce::Thread::sleep (20);
        juce::Timer::callPendingTimersSynchronously();
    }
    CHECK (routing.getReportedLatency() == published.mainOut);
    CHECK (processor.getLatencySamples() == published.mainOut);

    juce::AudioBuffer<float> audio (2, 64);
    juce::MidiBuffer midi;
    audio.clear();
    processor.processBlock (audio, midi);
    CHECK (routing.getReportedLatency() == engineLatency);
    processor.releaseResources();
}

LUTHIER_TEST (HostLatencyThread, aStoppedHostHearsAboutALatencyChange)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (48000.0, 64);
    auto* oversampling = dynamic_cast<juce::AudioParameterChoice*> (processor.getState().getParameter (ParamIDs::oversample));
    CHECK (oversampling != nullptr);
    if (oversampling == nullptr)
        return;

    int changed = 0;
    for (int choice = 0; choice < oversampling->choices.size(); ++choice)
    {
        const int before = processor.getLatencySamples();
        // A preset or a session load while the transport is stopped: the
        // structure is applied, and no audio block follows.
        oversampling->setValueNotifyingHost (oversampling->convertTo0to1 ((float) choice));
        processor.getParameterBridge().applyAllNow();
        const int expected = processor.getEngine().getLatencySamples();
        changed += expected != before ? 1 : 0;
        CHECK (processor.getRouting().getReportedLatency() == expected);
        for (int attempt = 0; attempt < 20 && processor.getLatencySamples() != expected; ++attempt)
        {
            juce::Thread::sleep (25);
            juce::Timer::callPendingTimersSynchronously();
        }
        CHECK (processor.getLatencySamples() == expected);
    }
    CHECK (changed >= 1);
    processor.releaseResources();
}
