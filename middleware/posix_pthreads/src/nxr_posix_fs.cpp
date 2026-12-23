/**
 * @file nxr_posix_fs.cpp
 * @brief Zero-heap POSIX file API backed by a fixed static Eclipse FileX descriptor table.
 */
#include "nxr_posix_fs.h"
#include <string.h>

namespace {

constexpr int kFdBase = 3;

struct FdSlot {
    FX_FILE file;
    bool used;
    bool readable;
    bool writable;
    bool append;
};

FX_MEDIA* g_media = nullptr;
FdSlot g_fds[NXR_POSIX_MAX_FDS]{};

FdSlot* lookup_fd(int fd) {
    const int idx = fd - kFdBase;
    if (idx < 0 || idx >= NXR_POSIX_MAX_FDS || !g_fds[idx].used) return nullptr;
    return &g_fds[idx];
}

} // namespace

extern "C" {

int nxr_posix_fs_mount(FX_MEDIA* media) {
    if (!media) return -1;
    g_media = media;
    memset(g_fds, 0, sizeof(g_fds));
    return 0;
}

void nxr_posix_fs_unmount(void) {
    for (int i = 0; i < NXR_POSIX_MAX_FDS; ++i) {
        if (g_fds[i].used) {
            (void)fx_file_close(&g_fds[i].file);
            g_fds[i].used = false;
        }
    }
    g_media = nullptr;
}

int nxr_open(const char* path, int flags, ...) {
    if (!g_media || !path || path[0] == '\0') return -1;
    int idx = -1;
    for (int i = 0; i < NXR_POSIX_MAX_FDS; ++i) {
        if (!g_fds[i].used) { idx = i; break; }
    }
    if (idx < 0) return -1;

    const int mode = flags & 3;
    const bool readable = (mode == NXR_O_RDONLY || mode == NXR_O_RDWR);
    const bool writable = (mode == NXR_O_WRONLY || mode == NXR_O_RDWR);
    const UINT open_type = writable ? FX_OPEN_FOR_WRITE : FX_OPEN_FOR_READ;
    char* cpath = const_cast<char*>(path);

    if ((flags & NXR_O_CREAT) != 0) {
        UINT cr = fx_file_create(g_media, cpath);
        if (cr != FX_SUCCESS && cr != FX_ALREADY_CREATED) return -1;
    }

    FdSlot& slot = g_fds[idx];
    memset(&slot, 0, sizeof(slot));
    if (fx_file_open(g_media, &slot.file, cpath, open_type) != FX_SUCCESS) return -1;

    if (writable && (flags & NXR_O_TRUNC) != 0) {
        if (fx_file_truncate_release(&slot.file, 0u) != FX_SUCCESS) {
            (void)fx_file_close(&slot.file);
            return -1;
        }
    }
    if ((flags & NXR_O_APPEND) != 0) {
        (void)fx_file_seek(&slot.file, slot.file.fx_file_current_file_size);
    }

    slot.used = true;
    slot.readable = readable;
    slot.writable = writable;
    slot.append = (flags & NXR_O_APPEND) != 0;
    return kFdBase + idx;
}

int nxr_close(int fd) {
    FdSlot* slot = lookup_fd(fd);
    if (!slot) return -1;
    const UINT st = fx_file_close(&slot->file);
    slot->used = false;
    return st == FX_SUCCESS ? 0 : -1;
}

int64_t nxr_read(int fd, void* buf, size_t count) {
    FdSlot* slot = lookup_fd(fd);
    if (!slot || !slot->readable || (!buf && count > 0u)) return -1;
    if (count == 0u) return 0;
    ULONG actual = 0u;
    const UINT st = fx_file_read(&slot->file, buf, static_cast<ULONG>(count), &actual);
    if (st == FX_END_OF_FILE) return 0;
    return st == FX_SUCCESS ? static_cast<int64_t>(actual) : -1;
}

int64_t nxr_write(int fd, const void* buf, size_t count) {
    FdSlot* slot = lookup_fd(fd);
    if (!slot || !slot->writable || (!buf && count > 0u)) return -1;
    if (count == 0u) return 0;
    if (slot->append) {
        (void)fx_file_seek(&slot->file, slot->file.fx_file_current_file_size);
    }
    const UINT st = fx_file_write(&slot->file, const_cast<void*>(buf), static_cast<ULONG>(count));
    return st == FX_SUCCESS ? static_cast<int64_t>(count) : -1;
}

int64_t nxr_lseek(int fd, int64_t offset, int whence) {
    FdSlot* slot = lookup_fd(fd);
    if (!slot) return -1;
    int64_t base = 0;
    if (whence == NXR_SEEK_SET) base = 0;
    else if (whence == NXR_SEEK_CUR) base = static_cast<int64_t>(slot->file.fx_file_current_file_offset);
    else if (whence == NXR_SEEK_END) base = static_cast<int64_t>(slot->file.fx_file_current_file_size);
    else return -1;
    const int64_t target = base + offset;
    if (target < 0) return -1;
    if (fx_file_seek(&slot->file, static_cast<ULONG>(target)) != FX_SUCCESS) return -1;
    return target;
}

int nxr_unlink(const char* path) {
    if (!g_media || !path) return -1;
    return fx_file_delete(g_media, const_cast<char*>(path)) == FX_SUCCESS ? 0 : -1;
}

int nxr_mkdir(const char* path) {
    if (!g_media || !path) return -1;
    return fx_directory_create(g_media, const_cast<char*>(path)) == FX_SUCCESS ? 0 : -1;
}

int nxr_stat(const char* path, nxr_stat_t* st) {
    if (!g_media || !path || !st) return -1;
    UINT attrs = 0u;
    ULONG size = 0u;
    if (fx_directory_information_get(g_media, const_cast<char*>(path), &attrs, &size,
                                     FX_NULL, FX_NULL, FX_NULL, FX_NULL, FX_NULL, FX_NULL) != FX_SUCCESS) {
        return -1;
    }
    st->st_size = static_cast<uint64_t>(size);
    st->st_mode = (attrs & FX_DIRECTORY) != 0u ? NXR_S_IFDIR : NXR_S_IFREG;
    return 0;
}

int nxr_fsync(int fd) {
    if (!g_media || !lookup_fd(fd)) return -1;
    return fx_media_flush(g_media) == FX_SUCCESS ? 0 : -1;
}

} // extern "C"
