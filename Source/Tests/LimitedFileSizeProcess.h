// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#pragma once

#include <juce_core/juce_core.h>

#if JUCE_LINUX || JUCE_MAC
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <string>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

namespace luthier::tests
{
enum class LimitedFileProcess { runChecks, passed, failed };

inline LimitedFileProcess runWithFileSizeLimit (const char* selector, rlim_t maxBytes)
{
    struct rlimit limit {};
    const bool haveLimit = getrlimit (RLIMIT_FSIZE, &limit) == 0;
    if (! haveLimit) return LimitedFileProcess::failed;
    if (const auto* childSelector = std::getenv ("LUTHIER_TEST_FILE_LIMIT_CHILD"))
        return std::strcmp (childSelector, selector) == 0 && limit.rlim_cur == maxBytes
            ? LimitedFileProcess::runChecks : LimitedFileProcess::failed;
    // Apply the small write limit to a fresh copy of this test only.
    const auto binary = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName().toStdString();
    const auto marker = std::string ("LUTHIER_TEST_FILE_LIMIT_CHILD=") + selector;
    const auto pid = fork();
    if (pid == 0)
    {
        limit.rlim_cur = maxBytes;
        struct sigaction ignore {};
        ignore.sa_handler = SIG_IGN;
        sigemptyset (&ignore.sa_mask);
        if (sigaction (SIGXFSZ, &ignore, nullptr) != 0 || setrlimit (RLIMIT_FSIZE, &limit) != 0) _exit (126);
        // The shard counts the parent runner's summary and manifest only.
        const int sink = open ("/dev/null", O_WRONLY);
        if (sink < 0 || dup2 (sink, STDOUT_FILENO) < 0) _exit (126);
        if (sink != STDOUT_FILENO) close (sink);
        execl ("/usr/bin/env", "env", "LUTHIER_TEST_MANIFEST=", marker.c_str(), binary.c_str(),
               selector, (char*) nullptr);
        _exit (127);
    }
    if (pid <= 0) return LimitedFileProcess::failed;
    int status = 0;
    pid_t completed;
    do { completed = waitpid (pid, &status, 0); } while (completed == -1 && errno == EINTR);
    return completed == pid && WIFEXITED (status) && WEXITSTATUS (status) == 0
        ? LimitedFileProcess::passed : LimitedFileProcess::failed;
}
} // namespace luthier::tests
#endif
