#include "UpdateDownloader.h"

#include <cerrno>
#include <system_error>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#else
 #include <fcntl.h>
 #include <stdio.h>
 #include <sys/stat.h>
 #include <unistd.h>
#endif

namespace luthier
{

namespace
{
    juce::String fileError (int code)
    {
        return juce::String (std::error_code (code, std::system_category()).message());
    }

    // createDirectory() accepts an already existing directory. Acquire a new
    // directory atomically so cleanup can only remove this download's files.
    struct DownloadStaging
    {
        juce::File directory;

        ~DownloadStaging()
        {
            if (directory != juce::File())
                directory.deleteRecursively();
        }

        bool create (const juce::File& downloads, juce::String& error)
        {
            for (int attempt = 0; attempt < 32; ++attempt)
            {
                const auto candidate = downloads.getChildFile (".Luthier-download-" + juce::Uuid().toString());
               #if JUCE_WINDOWS
                const bool created = CreateDirectoryW (candidate.getFullPathName().toWideCharPointer(), nullptr) != 0;
                const auto code = created ? 0 : (int) GetLastError();
                const bool collision = code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS;
               #else
                const bool created = ::mkdir (candidate.getFullPathName().toRawUTF8(), 0700) == 0;
                const auto code = created ? 0 : errno;
                const bool collision = code == EEXIST;
               #endif
                if (created)
                {
                    directory = candidate;
                    return true;
                }

                if (! collision)
                {
                    error = "Could not create a download staging folder: " + fileError (code) + ".";
                    return false;
                }
            }

            error = "Could not reserve a separate folder for this download.";
            return false;
        }
    };

    enum class Publication { succeeded, collision, failed };

    Publication publishWithoutReplacing (const juce::File& source, const juce::File& destination, int& code)
    {
       #if JUCE_WINDOWS
        // Both paths are on the Downloads volume. No replace or cross-volume
        // copy flag: the complete closed file must appear without a partial copy.
        if (MoveFileExW (source.getFullPathName().toWideCharPointer(),
                         destination.getFullPathName().toWideCharPointer(), MOVEFILE_WRITE_THROUGH) != 0)
            return Publication::succeeded;

        code = (int) GetLastError();
        return code == ERROR_FILE_EXISTS || code == ERROR_ALREADY_EXISTS
                   ? Publication::collision : Publication::failed;
       #else
        const auto from = source.getFullPathName().toUTF8();
        const auto to = destination.getFullPathName().toUTF8();
       #if JUCE_LINUX
        if (::renameat2 (AT_FDCWD, from.getAddress(), AT_FDCWD, to.getAddress(), RENAME_NOREPLACE) == 0)
            return Publication::succeeded;
        code = errno;
       #elif JUCE_MAC
        if (::renamex_np (from.getAddress(), to.getAddress(), RENAME_EXCL) == 0)
            return Publication::succeeded;
        code = errno;
       #else
        code = ENOTSUP;
       #endif

        if (code == EEXIST)
            return Publication::collision;

        // Some filesystems lack exclusive rename. A hard link also publishes
        // the already complete bytes without replacing a name. If neither is
        // supported, fail rather than introducing a check-then-overwrite race.
        if (code == ENOSYS || code == EINVAL || code == ENOTSUP || code == EOPNOTSUPP)
        {
            if (::link (from.getAddress(), to.getAddress()) == 0)
                return Publication::succeeded;
            code = errno;
            if (code == EEXIST)
                return Publication::collision;
        }

        return Publication::failed;
       #endif
    }

    struct UrlFetcher final : UpdateDownloader::Fetcher
    {
        bool fetch (const juce::String& url, juce::OutputStream& out,
                    const std::function<bool()>& shouldStop, juce::String& error) override
        {
            int status = 0;
            auto options = juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                             .withConnectionTimeoutMs (15000)
                             .withStatusCode (&status)
                             .withNumRedirectsToFollow (5);

            auto in = juce::URL (url).createInputStream (options);

            if (in == nullptr)
            {
                error = "Could not connect.";
                return false;
            }

            if (status >= 400)
            {
                error = "The server answered " + juce::String (status) + ".";
                return false;
            }

            juce::HeapBlock<char> buffer (65536);

            while (! in->isExhausted())
            {
                if (shouldStop())
                {
                    error = "Cancelled.";
                    return false;
                }

                const auto n = in->read (buffer.get(), 65536);

                if (n < 0)
                {
                    error = "The download was interrupted.";
                    return false;
                }

                if (n == 0)
                    break;

                if (! out.write (buffer.get(), (size_t) n))
                {
                    error = "Could not write the file.";
                    return false;
                }
            }

            return true;
        }
    };
}

std::unique_ptr<UpdateDownloader::Fetcher> UpdateDownloader::createUrlFetcher()
{
    return std::make_unique<UrlFetcher>();
}

UpdateDownloader::UpdateDownloader (std::unique_ptr<Fetcher> f)
    : juce::Thread ("Luthier update download"), fetcher (std::move (f))
{
}

UpdateDownloader::~UpdateDownloader()
{
    stopThread (5000);
}

juce::File UpdateDownloader::getDownloadsFolder()
{
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Downloads");
}

juce::File UpdateDownloader::destinationFor (const juce::String& url, const juce::File& downloads)
{
    auto path = url.upToFirstOccurrenceOf ("?", false, false).upToFirstOccurrenceOf ("#", false, false);

    while (path.endsWithChar ('/'))
        path = path.dropLastCharacters (1);

    auto name = juce::URL::removeEscapeChars (path.fromLastOccurrenceOf ("/", false, false));
    name = juce::File::createLegalFileName (name).trim();

    // Nothing usable after the host (or a path like "/.."): a generic name.
    if (name.isEmpty() || name == "." || name == ".." || path.endsWith ("//" + name))
        name = "Luthier-update";

    auto destination = downloads.getChildFile (name);

    if (destination.exists())
        destination = downloads.getNonexistentChildFile (destination.getFileNameWithoutExtension(),
                                                         destination.getFileExtension(), true);

    return destination;
}

UpdateDownloader::Outcome UpdateDownloader::downloadNow (const juce::String& url, const juce::File& downloads)
{
    Outcome outcome;

    if (fetcher == nullptr || url.isEmpty())
    {
        outcome.error = "Nothing to download.";
        return outcome;
    }

    if (! downloads.isDirectory() && ! downloads.createDirectory().wasOk())
    {
        outcome.error = "Could not create " + downloads.getFullPathName() + ".";
        return outcome;
    }

    DownloadStaging staging;
    if (! staging.create (downloads, outcome.error))
        return outcome;

    const auto part = staging.directory.getChildFile ("download.part");

    bool ok = false;

    {
        juce::FileOutputStream out (part);

        if (! out.openedOk())
        {
            outcome.error = "Could not write to " + downloads.getFullPathName() + ".";
            return outcome;
        }

        ok = fetcher->fetch (url, out, [this] { return threadShouldExit(); }, outcome.error);
        out.flush();
        ok = ok && ! out.getStatus().failed();
    }

    if (! ok)
    {
        if (outcome.error.isEmpty())
            outcome.error = "The download failed.";
        return outcome;
    }

    // Choose after fetching, then let the filesystem refuse any later collision.
    // File::moveFileTo deletes its destination, so it cannot be used here even
    // after an exists() check. Only our owned staging directory is ever removed.
    auto destination = destinationFor (url, downloads);
    const auto baseName = destination.getFileNameWithoutExtension();
    const auto extension = destination.getFileExtension();

    for (int attempt = 0; attempt < 32; ++attempt)
    {
        int code = 0;
        const auto published = publishWithoutReplacing (part, destination, code);
        if (published == Publication::succeeded)
        {
            outcome.succeeded = true;
            outcome.file = destination;
            return outcome;
        }

        if (published == Publication::failed)
        {
            outcome.error = "Could not safely save the downloaded installer without replacing another file: "
                          + fileError (code) + ". Open Release notes to download with your browser.";
            return outcome;
        }

        // A concurrent writer (or a dangling link) claimed that name. A fresh
        // suffix avoids repeatedly selecting an apparently absent linked path.
        destination = downloads.getChildFile (baseName + " (" + juce::Uuid().toString() + ")" + extension);
    }

    outcome.error = "Could not reserve a new installer name; existing downloads were left unchanged.";
    return outcome;
}

bool UpdateDownloader::start (const juce::String& url, std::function<void (Outcome)> onDone,
                              const juce::File& downloads)
{
    if (isThreadRunning())
        return false;

    pendingUrl = url;
    pendingFolder = downloads;
    pendingDone = std::move (onDone);
    return startThread();
}

void UpdateDownloader::run()
{
    auto outcome = downloadNow (pendingUrl, pendingFolder);

    if (threadShouldExit())
        return;

    if (auto done = pendingDone)
        juce::MessageManager::callAsync ([done, outcome] { done (outcome); });
}

} // namespace luthier
