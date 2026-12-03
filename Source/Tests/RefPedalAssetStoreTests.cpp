#include "TestFramework.h"
#include "../ReferencePedals/Services/AssetStore.h"
#include <atomic>

using namespace luthier::reference;

namespace
{
struct AssetDirectory
{
    juce::File path = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("asset-idempotence-" + juce::Uuid().toString());
    ~AssetDirectory() { path.deleteRecursively(); }
};
}

LUTHIER_TEST (RefPedalAssetStore, repeatedSyncAndAsyncPutsKeepTheVerifiedFile)
{
    AssetDirectory directory;
    auto store = std::make_unique<AssetStore> (directory.path);
    const auto blob = std::make_shared<const std::vector<uint8_t>> (
        std::initializer_list<uint8_t> { 1, 2, 3, 4, 5, 6, 7, 8 });
    const auto hash = AssetStore::hashBlob (blob->data(), blob->size());
    const bool saved = store->putBlob (hash, blob->data(), blob->size());
    CHECK (saved);
    if (! saved) return;
    const auto file = store->getBlobPath (hash);
    CHECK (file.existsAsFile());
    if (! file.existsAsFile()) return;

    // A known old timestamp detects replacement without a sleep or a clock
    // resolution assumption. Reusing an immutable page must not flush it again.
    const juce::Time originalTime (946684800000LL);
    CHECK (file.setLastModificationTime (originalTime));
    const auto storedTime = file.getLastModificationTime();
    for (int repeat = 0; repeat < 8; ++repeat)
        CHECK (store->putBlob (hash, blob->data(), blob->size()));
    CHECK (file.getLastModificationTime() == storedTime);
    CHECK (store->getBlobPath (hash) == file);

    CHECK (file.setLastModificationTime (originalTime));
    std::atomic<int> completed { 0 }, failed { 0 };
    for (int repeat = 0; repeat < 8; ++repeat)
        store->putBlobAsync (hash, blob, [&] (bool ok)
        {
            ++completed;
            if (! ok) ++failed;
        });
    store.reset(); // Destruction drains every callback, without a timing gate.
    CHECK (completed.load() == 8);
    CHECK (failed.load() == 0);
    CHECK (file.getLastModificationTime() == storedTime);
    juce::MemoryBlock data;
    CHECK (file.loadFileAsData (data));
    CHECK (AssetStore::hashBlob (static_cast<const uint8_t*> (data.getData()), data.getSize()) == hash);
}

LUTHIER_TEST (RefPedalAssetStore, aVerifiedTargetDoesNotAcceptMismatchedInput)
{
    AssetDirectory directory;
    auto store = std::make_unique<AssetStore> (directory.path);
    const std::array<uint8_t, 4> bytes { 9, 8, 7, 6 };
    const auto hash = AssetStore::hashBlob (bytes.data(), bytes.size());
    const bool saved = store->putBlob (hash, bytes.data(), bytes.size());
    CHECK (saved);
    if (! saved) return;
    const auto file = store->getBlobPath (hash);
    CHECK (file.setLastModificationTime (juce::Time (946684800000LL)));
    const auto storedTime = file.getLastModificationTime();
    const auto wrong = std::make_shared<const std::vector<uint8_t>> (
        std::initializer_list<uint8_t> { 9, 8, 7, 5 });
    CHECK (! store->putBlob (hash, wrong->data(), wrong->size()));
    CHECK (! store->putBlob (hash, nullptr, bytes.size()));
    std::atomic<bool> completed { false }, accepted { true };
    store->putBlobAsync (hash, wrong, [&] (bool ok) { accepted = ok; completed = true; });
    store.reset();
    CHECK (completed.load());
    CHECK (! accepted.load());
    CHECK (file.getLastModificationTime() == storedTime);
    juce::MemoryBlock data;
    CHECK (file.loadFileAsData (data));
    CHECK (AssetStore::hashBlob (static_cast<const uint8_t*> (data.getData()), data.getSize()) == hash);
}

LUTHIER_TEST (RefPedalAssetStore, aVerifiedReadOnlyBlobCanBeReusedWithoutChangingPermissions)
{
    AssetDirectory directory;
    AssetStore store (directory.path);
    const std::array<uint8_t, 4> bytes { 2, 4, 6, 8 };
    const auto hash = AssetStore::hashBlob (bytes.data(), bytes.size());
    const bool saved = store.putBlob (hash, bytes.data(), bytes.size());
    CHECK (saved);
    if (! saved) return;
    const auto file = store.getBlobPath (hash);
    CHECK (file.setReadOnly (true));
    const bool couldWrite = file.hasWriteAccess(); // A privileged POSIX runner may still write.
    CHECK (store.putBlob (hash, bytes.data(), bytes.size()));
    CHECK (file.hasWriteAccess() == couldWrite);
    CHECK (store.getBlobPath (hash) == file);
    CHECK (file.setReadOnly (false)); // Restore the test fixture for Windows cleanup.
}

LUTHIER_TEST (RefPedalAssetStore, corruptAndTruncatedTargetsAreRepaired)
{
    AssetDirectory directory;
    AssetStore store (directory.path);
    const std::array<uint8_t, 4> bytes { 1, 3, 5, 7 }, corrupt { 1, 3, 5, 8 };
    const auto hash = AssetStore::hashBlob (bytes.data(), bytes.size());
    const bool saved = store.putBlob (hash, bytes.data(), bytes.size());
    CHECK (saved);
    if (! saved) return;
    const auto file = store.getBlobPath (hash);
    for (const auto size : { corrupt.size(), corrupt.size() - 1 })
    {
        CHECK (file.replaceWithData (corrupt.data(), size));
        CHECK (store.getBlobPath (hash) == juce::File());
        CHECK (store.putBlob (hash, bytes.data(), bytes.size()));
        CHECK (store.getBlobPath (hash) == file);
        juce::MemoryBlock data;
        CHECK (file.loadFileAsData (data));
        CHECK (data.getSize() == bytes.size());
        CHECK (AssetStore::hashBlob (static_cast<const uint8_t*> (data.getData()), data.getSize()) == hash);
    }
}

LUTHIER_TEST (RefPedalAssetStore, emptyBlobIsVerifiedBeforeReuse)
{
    AssetDirectory directory;
    AssetStore store (directory.path);
    const auto hash = AssetStore::hashBlob (nullptr, 0);
    const bool saved = store.putBlob (hash, nullptr, 0);
    CHECK (saved);
    if (! saved) return;
    const auto file = store.getBlobPath (hash);
    CHECK (file.setLastModificationTime (juce::Time (946684800000LL)));
    const auto storedTime = file.getLastModificationTime();
    CHECK (store.putBlob (hash, nullptr, 0));
    CHECK (file.getLastModificationTime() == storedTime);
    CHECK (store.getBlobPath (hash) == file);
    const uint8_t extra = 42;
    CHECK (file.replaceWithData (&extra, sizeof extra));
    CHECK (store.putBlob (hash, nullptr, 0));
    CHECK (store.getBlobPath (hash) == file);
    CHECK (file.getSize() == 0);
}
