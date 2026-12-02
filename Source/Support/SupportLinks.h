#pragma once

/*  Publisher links used by Help and Debug. Builds may override these
    string literals with LUTHIER_HOMEPAGE_URL, LUTHIER_SOURCE_URL and
    LUTHIER_SUPPORT_EMAIL. A private support mailbox is optional. */
#include <string_view>

namespace luthier
{
namespace SupportLinks
{
   #ifndef LUTHIER_HOMEPAGE_URL
    #define LUTHIER_HOMEPAGE_URL "https://github.com/djshellshoxxx/luthier#readme"
   #endif

   #ifndef LUTHIER_SOURCE_URL
    #define LUTHIER_SOURCE_URL "https://github.com/djshellshoxxx/luthier"
   #endif

   #ifndef LUTHIER_SUPPORT_EMAIL
    #define LUTHIER_SUPPORT_EMAIL ""
   #endif

    inline constexpr const char* homepageUrl  = LUTHIER_HOMEPAGE_URL;
    inline constexpr const char* sourceUrl    = LUTHIER_SOURCE_URL;
    inline constexpr const char* supportEmail = LUTHIER_SUPPORT_EMAIL;

    constexpr bool isConfigured (std::string_view destination) noexcept
    {
        // Existing publisher builds may still supply the old reserved domains.
        const auto scheme = destination.find ("://");
        if (scheme != destination.npos)
            destination.remove_prefix (scheme + 3);
        const auto host = destination.substr (0, destination.find_first_of ("/:?#"));
        constexpr std::string_view reserved = ".example";
        return ! host.empty() && (host.size() < reserved.size()
                                  || host.substr (host.size() - reserved.size()) != reserved);
    }

    constexpr bool areConfigured() noexcept
    {
        return isConfigured (homepageUrl) && isConfigured (sourceUrl) && isConfigured (supportEmail);
    }
}
} // namespace luthier
