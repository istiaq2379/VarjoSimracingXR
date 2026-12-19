// srxr: the SimRacingXR command-line launcher (M2, first version of M8d; SR-09,
// SR-12 in part, IF-10, IT-02). Owner: frontend-dev. Everything it decides is in SrxrCli
// (portable); this file only turns the UTF-16 arguments into UTF-8.
#include "CliWin.h"
#include "WinUtil.h"

#include <string>
#include <vector>

#ifndef SRXR_CLI_VERSION
#define SRXR_CLI_VERSION "0.0.0"
#endif
#ifndef SRXR_BUILD_COMMIT
#define SRXR_BUILD_COMMIT "local"
#endif
#ifndef SRXR_BUILD_BRANCH
#define SRXR_BUILD_BRANCH "local"
#endif

int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        args.push_back(srxr::frontend::win::narrow(argv[i]));
    }
    srxr::frontend::cli::WindowsCliPlatform platform;
    return srxr::frontend::cli::runCli(args, platform, {SRXR_CLI_VERSION, SRXR_BUILD_COMMIT, SRXR_BUILD_BRANCH});
}
