// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#include <unistd.h>
#endif

namespace mkwvk::shot_publish {

enum class Result { published, occupied, unsupported, failed };

// The source already holds a complete PNG. Publish in its directory with no
// replacement and no interval during which the destination holds partial data.
inline Result no_replace(const std::filesystem::path& source, const std::filesystem::path& destination) {
#ifdef _WIN32
    if (MoveFileExW(source.c_str(), destination.c_str(), 0)) return Result::published;
    const DWORD error = GetLastError();
    if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) return Result::occupied;
    if (error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION) return Result::unsupported;
    return Result::failed;
#else
#if defined(__linux__) && defined(SYS_renameat2)
    constexpr unsigned rename_noreplace = 1;
    if (syscall(SYS_renameat2, AT_FDCWD, source.c_str(), AT_FDCWD, destination.c_str(), rename_noreplace) == 0)
        return Result::published;
    if (errno == EEXIST) return Result::occupied;
    if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP) return Result::failed;
#endif
    // The caller owns source and removes it after a successful link.
    if (link(source.c_str(), destination.c_str()) == 0) return Result::published;
    if (errno == EEXIST) return Result::occupied;
    if (errno == EPERM || errno == EOPNOTSUPP || errno == ENOSYS || errno == EXDEV) return Result::unsupported;
    return Result::failed;
#endif
}

}   // namespace mkwvk::shot_publish
