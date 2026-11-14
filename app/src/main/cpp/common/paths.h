//
// Created by critical on 10.03.2026.
//

#ifndef VEXA_EMULATOR_PATHS_H
#define VEXA_EMULATOR_PATHS_H

#include <string>

namespace Vexa::Common {
    struct Paths {
        std::string executable;
        std::string rootfs;
        std::string thunkHost;
        std::string thunkGuest;
        std::string workingDir;
        std::string artifactDir;

        int seccompFd{-1}; // Consumed by FEX before executing the re-exec guest.
        int execFd{-1}; // Inherited ELF descriptor; -1 selects a pathname launch.
        bool preserveGuestStdio{false}; // exec must retain guest pipes/redirections.
    };
}

#endif //VEXA_EMULATOR_PATHS_H
