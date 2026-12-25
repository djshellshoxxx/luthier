// The looper's workers write their first pages at the same moment, into a
// folder nobody has made yet. None of those writes may be reported as failed:
// the loop would be marked as not saved.
#include "TestFramework.h"
#include "../ReferencePedals/Services/AssetStore.h"
#include <atomic>
#include <thread>
#include <vector>

using namespace luthier::reference;

LUTHIER_TEST (RefPedalAssetStoreRace, firstWritesFromSeveralThreadsAllSucceed)
{
    const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
        .getChildFile ("asset-store-race-" + juce::Uuid().toString());
    constexpr int writers = 4, rounds = 200;
    int failed = 0;

    for (int round = 0; round < rounds; ++round)
    {
        AssetStore store (root.getChildFile (juce::String (round)).getChildFile ("Loops"));
        std::atomic<int> ready { 0 }, failures { 0 };
        std::vector<std::thread> threads;

        for (int w = 0; w < writers; ++w)
            threads.emplace_back ([&, w]
            {
                const std::vector<uint8_t> bytes (64, uint8_t (w + 1));
                const auto hash = AssetStore::hashBlob (bytes.data(), bytes.size());
                ++ready;
                while (ready.load() < writers) {}   // start together
                if (! store.putBlob (hash, bytes.data(), bytes.size()) || ! store.hasBlob (hash))
                    ++failures;
            });

        for (auto& thread : threads)
            thread.join();
        failed += failures.load();
    }

    CHECK_MSG (failed == 0, juce::String (failed) + " writes were refused");
    CHECK (root.deleteRecursively());
}
