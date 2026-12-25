// A new recording may start on the base loop while its worker is still folding
// an overdub layer into it. This pins the interleaving that used to read past
// an empty page: the restart lands between the two page reads of one step.
#include "TestFramework.h"
#include "../ReferencePedals/Common/LooperStorage.h"
#include "../ReferencePedals/Services/AssetStore.h"
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

using namespace luthier::reference;
using luthier::reference::common::LooperStorage;

namespace
{
// Real files, with one armed page read held inside the merge worker.
class ReadGateStore final : public IAssetStore
{
public:
    explicit ReadGateStore (juce::File directory) : store (std::move (directory)) {}
    ~ReadGateStore() override { release(); }

    bool putBlob (const AssetHash& hash, const uint8_t* data, size_t size) override { return store.putBlob (hash, data, size); }
    bool hasBlob (const AssetHash& hash) const override { return store.hasBlob (hash); }
    juce::File getBlobPath (const AssetHash& hash) const override
    {
        {
            std::unique_lock<std::mutex> lock (mutex);
            if (armed)
            {
                entered = true;
                changed.notify_all();
                changed.wait_for (lock, std::chrono::seconds (10), [this] { return ! armed; });
            }
        }
        return store.getBlobPath (hash);
    }
    void putBlobAsync (const AssetHash& hash, AssetBlob blob, std::function<void (bool)> done) override
    { store.putBlobAsync (hash, std::move (blob), std::move (done)); }
    void getBlobAsync (const AssetHash& hash, std::function<void (AssetBlob)> done) override
    { store.getBlobAsync (hash, std::move (done)); }
    std::vector<AssetHash> findMissing (const std::vector<AssetHash>& hashes) const override { return store.findMissing (hashes); }

    void arm()
    {
        const std::lock_guard<std::mutex> lock (mutex);
        armed = true; entered = false;
    }
    bool waitUntilHeld()
    {
        std::unique_lock<std::mutex> lock (mutex);
        return changed.wait_for (lock, std::chrono::seconds (5), [this] { return entered; });
    }
    void release()
    {
        { const std::lock_guard<std::mutex> lock (mutex); armed = false; }
        changed.notify_all();
    }

private:
    AssetStore store;
    mutable std::mutex mutex;
    mutable std::condition_variable changed;
    mutable bool armed = false, entered = false;
};
}

LUTHIER_TEST (RefPedalLooperMergeRestart, recordingOverAMergingLoopDiscardsTheStaleStep)
{
    const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory)
        .getChildFile ("looper-merge-restart-" + juce::Uuid().toString());
    {
        ReadGateStore store (directory);
        LooperStorage base, layer; // the layer's destructor waits for the merge to return it
        LooperStorage::Config config;
        config.pageFrames = 16; config.maxFrames = 64; config.writePages = 4;
        config.readPages = 4; config.readAhead = 1;
        CHECK (base.prepare (store, config));
        CHECK (layer.prepare (store, config));

        base.beginRecord();
        for (int i = 0; i < 32; ++i) CHECK (base.append (0.25, -0.25));
        CHECK (base.finishRecord());
        // Only the second page is overdubbed: the first stays an implicit zero
        // page, which decodes without comparing its length to a stored header.
        CHECK (layer.beginLayer (32));
        for (uint64_t i = 16; i < 32; ++i) CHECK (layer.add (i, 0.125, 0.125));
        CHECK (layer.finishRecord());
        AssetHash hash;
        CHECK (base.manifest (hash));
        CHECK (layer.manifest (hash));

        store.arm();
        const auto token = base.mergeLayer (layer);
        CHECK (token != 0);
        CHECK (store.waitUntilHeld()); // the worker is reading the base page
        base.beginRecord();
        store.release();

        // The abandoned merge returns the layer. Recording waits for that, so the
        // loop is still empty when the held step reads the layer's page.
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds (5);
        bool returned = false;
        while (! (returned = layer.beginLayer (16)) && std::chrono::steady_clock::now() < until)
            std::this_thread::yield();
        CHECK (returned);

        for (int i = 0; i < 16; ++i) CHECK (base.append (0.5, -0.5));
        CHECK (base.finishRecord());
        CHECK (base.manifest (hash));
        CHECK (! base.mergeComplete (token));
        CHECK (base.length() == 16);
        CHECK ((base.errors() & LooperStorage::ioFailure) == 0);
        double left = 0, right = 0;
        CHECK (base.read (3, left, right));
        CHECK_NEAR (left, 0.5, 0);
        CHECK_NEAR (right, -0.5, 0);
    }
    CHECK (directory.deleteRecursively());
}
