#include "TestFramework.h"
#include "../Updates/UpdateDownloader.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    struct DownloadFolder
    {
        juce::File path = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("LuthierDownloadTest-" + juce::Uuid().toString());
        ~DownloadFolder() { path.deleteRecursively(); }
    };

    struct ControlledFetcher final : UpdateDownloader::Fetcher
    {
        std::function<bool (juce::OutputStream&, juce::String&)> body;

        bool fetch (const juce::String&, juce::OutputStream& out,
                    const std::function<bool()>&, juce::String& error) override
        {
            return body (out, error);
        }
    };

    std::unique_ptr<ControlledFetcher> fetcherWith (
        std::function<bool (juce::OutputStream&, juce::String&)> body)
    {
        auto fetcher = std::make_unique<ControlledFetcher>();
        fetcher->body = std::move (body);
        return fetcher;
    }

    const juce::String downloadUrl = "https://luthier.example/Luthier-installer.bin";
}

LUTHIER_TEST (Updates, aSuccessfulDownloadPreservesAnExistingPartialFile)
{
    DownloadFolder folder;
    CHECK (folder.path.createDirectory().wasOk());
    const auto partial = folder.path.getChildFile ("Luthier-installer.bin.part");
    CHECK (partial.replaceWithText ("another download's partial bytes"));
    const auto before = partial.loadFileAsString();

    UpdateDownloader downloader (fetcherWith ([] (juce::OutputStream& out, juce::String&)
    {
        return out.writeText ("complete installer", false, false, nullptr);
    }));
    const auto result = downloader.downloadNow (downloadUrl, folder.path);

    CHECK_MSG (result.succeeded, result.error);
    CHECK (result.file.loadFileAsString() == "complete installer");
    CHECK (partial.loadFileAsString() == before);
    CHECK (folder.path.findChildFiles (juce::File::findFilesAndDirectories, false).size() == 2);
}

LUTHIER_TEST (Updates, aFailedDownloadPreservesAnExistingPartialFile)
{
    DownloadFolder folder;
    CHECK (folder.path.createDirectory().wasOk());
    const auto partial = folder.path.getChildFile ("Luthier-installer.bin.part");
    CHECK (partial.replaceWithText ("another download's partial bytes"));
    const auto before = partial.loadFileAsString();

    UpdateDownloader downloader (fetcherWith ([] (juce::OutputStream& out, juce::String& error)
    {
        out.writeText ("incomplete", false, false, nullptr);
        error = "injected fetch failure";
        return false;
    }));
    const auto result = downloader.downloadNow (downloadUrl, folder.path);

    CHECK (! result.succeeded);
    CHECK (result.error == "injected fetch failure");
    CHECK (partial.loadFileAsString() == before);
    CHECK (folder.path.findChildFiles (juce::File::findFilesAndDirectories, false).size() == 1);
}

LUTHIER_TEST (Updates, aFileCreatedDuringDownloadIsPreserved)
{
    DownloadFolder folder;
    CHECK (folder.path.createDirectory().wasOk());
    const auto collision = folder.path.getChildFile ("Luthier-installer.bin");

    UpdateDownloader downloader (fetcherWith ([&] (juce::OutputStream& out, juce::String&)
    {
        CHECK (collision.replaceWithText ("the other complete installer"));
        return out.writeText ("this complete installer", false, false, nullptr);
    }));
    const auto result = downloader.downloadNow (downloadUrl, folder.path);

    CHECK_MSG (result.succeeded, result.error);
    CHECK (result.file != collision);
    CHECK (result.file.loadFileAsString() == "this complete installer");
    CHECK (collision.loadFileAsString() == "the other complete installer");
    CHECK (folder.path.findChildFiles (juce::File::findFilesAndDirectories, false).size() == 2);
}

LUTHIER_TEST (Updates, aDirectoryCreatedDuringDownloadIsPreserved)
{
    DownloadFolder folder;
    CHECK (folder.path.createDirectory().wasOk());
    const auto collision = folder.path.getChildFile ("Luthier-installer.bin");

    UpdateDownloader downloader (fetcherWith ([&] (juce::OutputStream& out, juce::String&)
    {
        CHECK (collision.createDirectory().wasOk());
        return out.writeText ("complete installer", false, false, nullptr);
    }));
    const auto result = downloader.downloadNow (downloadUrl, folder.path);

    CHECK_MSG (result.succeeded, result.error);
    CHECK (result.file != collision);
    CHECK (result.file.loadFileAsString() == "complete installer");
    CHECK (collision.isDirectory());
    CHECK (folder.path.findChildFiles (juce::File::findFilesAndDirectories, false).size() == 2);
}

LUTHIER_TEST (Updates, overlappingDownloadsKeepBothCompletePayloads)
{
    DownloadFolder folder;
    CHECK (folder.path.createDirectory().wasOk());
    UpdateDownloader::Outcome secondResult;

    UpdateDownloader second (fetcherWith ([] (juce::OutputStream& out, juce::String&)
    {
        return out.writeText ("second complete installer", false, false, nullptr);
    }));
    UpdateDownloader first (fetcherWith ([&] (juce::OutputStream& out, juce::String&)
    {
        const bool prefixWritten = out.writeText ("first ", false, false, nullptr);
        // The second fetch finishes while the first owns its open staging file.
        // This is the filesystem interleaving of two workers, without a timer
        // or a scheduler-dependent race in the regression.
        secondResult = second.downloadNow (downloadUrl, folder.path);
        return prefixWritten && out.writeText ("complete installer", false, false, nullptr);
    }));
    const auto firstResult = first.downloadNow (downloadUrl, folder.path);

    CHECK_MSG (firstResult.succeeded, firstResult.error);
    CHECK_MSG (secondResult.succeeded, secondResult.error);
    CHECK (firstResult.file != secondResult.file);
    CHECK (firstResult.file.loadFileAsString() == "first complete installer");
    CHECK (secondResult.file.loadFileAsString() == "second complete installer");
    CHECK (folder.path.findChildFiles (juce::File::findFilesAndDirectories, false).size() == 2);
}

#if JUCE_LINUX || JUCE_MAC || JUCE_BSD
LUTHIER_TEST (Updates, aDanglingDownloadSymlinkIsNeverReplaced)
{
    DownloadFolder folder;
    CHECK (folder.path.createDirectory().wasOk());
    const auto target = folder.path.getChildFile ("missing-target.bin");
    const auto link = folder.path.getChildFile ("Luthier-installer.bin");
    const bool created = target.createSymbolicLink (link, false);
    CHECK (created);
    if (! created)
        return;

    CHECK (! link.exists());
    CHECK (link.isSymbolicLink());
    UpdateDownloader downloader (fetcherWith ([] (juce::OutputStream& out, juce::String&)
    {
        return out.writeText ("complete installer", false, false, nullptr);
    }));
    const auto result = downloader.downloadNow (downloadUrl, folder.path);

    // exists() cannot reserve this name. The final filesystem operation must
    // reject the dangling link, and the downloader must retry another name.
    CHECK_MSG (result.succeeded, result.error);
    CHECK (result.file != link);
    CHECK (result.file.loadFileAsString() == "complete installer");
    CHECK (link.isSymbolicLink());
    CHECK (link.getLinkedTarget() == target);
    CHECK (! target.exists());
    CHECK (folder.path.findChildFiles (juce::File::findDirectories, false,
                                      ".Luthier-download-*").isEmpty());
}
#endif
