#include "recording/Mp4Writer.hpp"
#include <charconv>
#include <cstring>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <map>
#include <memory>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace {
constexpr char tag[] = "user.v1.loop";
struct DirectoryCloser {
    void operator()(DIR* dir) const { closedir(dir); }
};
}

// 只有显式启用循环录像的新文件带标记。文件系统不支持时拒绝启用。
bool Mp4Writer::markSegment()
{
    if (!recording.maxSegments) return true;
    const char* name = path.c_str() + (path.find_last_of('/') + 1);
    if (fsetxattr(fd, tag, name, std::strlen(name), XATTR_CREATE))
        return fail("set loop marker", -errno);
    return true;
}

bool Mp4Writer::manageStorage(StorageCheck check) noexcept
try {
    const bool loop = recording.maxSegments > 0;
    const bool initialize = check == StorageCheck::Numbering;
    const bool checkSpace = check == StorageCheck::FreeSpace;
    if (initialize && !recording.segmentSeconds && !recording.eventMode) return true;

    const uint64_t reserve = uint64_t(recording.minFreeMiB) * 1048576;
    struct statvfs stats{};
    auto available = [&]() { return uint64_t(stats.f_bavail) * stats.f_frsize; };
    if (checkSpace) {
        if (fstatvfs(directory, &stats)) return fail("check space", -errno);
        if (available() >= reserve) return true;
        if (!loop || reserve > uint64_t(stats.f_blocks) * stats.f_frsize)
            return fail("free space below reserve", -ENOSPC);
    }

    // 重新打开目录以独立遍历，避免 dup 共享目录偏移。
    int scan = openat(directory, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (scan < 0) return fail("scan directory", -errno);
    std::unique_ptr<DIR, DirectoryCloser> entries(fdopendir(scan));
    if (!entries) {
        int error = errno;
        ::close(scan);
        return fail("read directory", -error);
    }
    auto prefix = recording.path.substr(recording.path.find_last_of('/') + 1);
    prefix.replace(prefix.size() - 4, 4, "-");
    struct Candidate { std::string name; dev_t device; ino_t inode; };
    std::map<int64_t, Candidate> files;
    uint64_t reclaimable = 0;
    while (true) {
        errno = 0;
        auto entry = readdir(entries.get());
        if (!entry) {
            if (errno) return fail("read entries", -errno);
            break;
        }
        std::string name(entry->d_name);
        if (name.compare(0, prefix.size(), prefix)) continue;
        const char* start = name.c_str() + prefix.size();
        int64_t number = 0;
        auto result = std::from_chars(start, name.c_str() + name.size(), number);
        if (result.ec != std::errc{} || number <= 0 || result.ptr - start < 6 ||
            (result.ptr - start > 6 && *start == '0')) continue;
        bool complete = !std::strcmp(result.ptr, ".mp4");
        if (!complete && std::strcmp(result.ptr, ".mp4.part")) continue;
        if (initialize && number > index) index = number;
        if (!loop || !complete || initialize) continue;
        struct stat st{};
        if (fstatat(directory, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) ||
            !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_uid != geteuid()) continue;
        int candidate = openat(directory, name.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (candidate < 0) continue;
        char value[256];
        auto length = fgetxattr(candidate, tag, value, sizeof value);
        ::close(candidate);
        if (length == ssize_t(name.size()) && !std::memcmp(value, name.data(), name.size())) {
            files.emplace(number, Candidate{name, st.st_dev, st.st_ino});
            reclaimable += uint64_t(st.st_blocks) * 512;
        }
    }
    if (initialize) return true;
    // 即使清空也达不到预留值时，不动已有录像。
    if (checkSpace && reclaimable < reserve - available())
        return fail("insufficient reclaimable space", -ENOSPC);
    size_t removed = 0;
    for (const auto& [number, file] : files) {
        if (checkSpace ? available() >= reserve : files.size() - removed <= size_t(recording.maxSegments))
            break;
        const auto& name = file.name;
        struct stat current{};
        if (fstatat(directory, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) ||
            current.st_dev != file.device || current.st_ino != file.inode || current.st_nlink != 1)
            return fail("segment changed during cleanup", -ESTALE);
        if (unlinkat(directory, name.c_str(), 0)) return fail("remove old segment", -errno);
        ++removed;
        std::fprintf(stderr, "Loop recording removed %s\n", name.c_str());
        if (fsync(directory)) return fail("sync cleanup", -errno);
        if (checkSpace && fstatvfs(directory, &stats)) return fail("refresh space", -errno);
    }
    if (checkSpace && available() < reserve) return fail("free space below reserve", -ENOSPC);
    return true;
} catch (...) {
    return fail("storage scan", -ENOMEM);
}
