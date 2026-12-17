#include <fs/vfs.h>
#include <fs/migfs.h>
#include <kernel/kheap.h>
#include <kernel/sync.h>
#include <libc/string.h>

typedef struct {
    int           in_use;
    char          path[MIGFS_MAX_FILENAME];
    uint32_t      flags;
    uint32_t      offset;
    migfs_file_t* mf;
} vfs_fd_entry_t;

static vfs_fd_entry_t fd_table[VFS_MAX_FDS];
static spinlock_t vfs_lock = SPINLOCK_INIT;

void vfs_init(void) {
    spinlock_init(&vfs_lock);
    memset(fd_table, 0, sizeof(fd_table));
}

int vfs_open(const char* path, uint32_t flags) {
    if (!path || path[0] == '\0') return -1;

    migfs_file_t* mf = migfs_open(path);
    if (!mf && (flags & VFS_O_CREAT)) {
        if (migfs_create(path, "", 0, 0) == 0) {
            mf = migfs_open(path);
        }
    }
    if (!mf) return -1;

    spinlock_acquire(&vfs_lock);
    // Reserva FDs 0,1,2 para stdin/stdout/stderr
    for (int i = 3; i < VFS_MAX_FDS; i++) {
        if (!fd_table[i].in_use) {
            fd_table[i].in_use = 1;
            strncpy(fd_table[i].path, mf->name, MIGFS_MAX_FILENAME - 1);
            fd_table[i].path[MIGFS_MAX_FILENAME - 1] = '\0';
            fd_table[i].flags = flags;
            fd_table[i].offset = (flags & VFS_O_APPEND) ? mf->size : 0;
            fd_table[i].mf = mf;
            spinlock_release(&vfs_lock);
            return i;
        }
    }
    spinlock_release(&vfs_lock);
    return -2;
}

int vfs_close(int fd) {
    if (fd < 3 || fd >= VFS_MAX_FDS) return -1;
    spinlock_acquire(&vfs_lock);
    fd_table[fd].in_use = 0;
    fd_table[fd].mf = NULL;
    spinlock_release(&vfs_lock);
    return 0;
}

int vfs_read(int fd, void* buf, size_t count) {
    if (fd < 3 || fd >= VFS_MAX_FDS || !buf || count == 0) return -1;
    vfs_fd_entry_t* e = &fd_table[fd];
    if (!e->in_use || !e->mf || !e->mf->data) return -1;

    if (e->offset >= e->mf->size) return 0;
    size_t avail = e->mf->size - e->offset;
    size_t to_read = (count < avail) ? count : avail;

    memcpy(buf, e->mf->data + e->offset, to_read);
    e->offset += (uint32_t)to_read;
    return (int)to_read;
}

int vfs_write(int fd, const void* buf, size_t count) {
    if (fd < 3 || fd >= VFS_MAX_FDS || !buf || count == 0) return -1;
    vfs_fd_entry_t* e = &fd_table[fd];
    if (!e->in_use || !e->mf) return -1;

    size_t end_pos = e->offset + count;
    size_t new_size = (end_pos > e->mf->size) ? end_pos : e->mf->size;
    char* tmp = (char*)kmalloc(new_size);
    if (!tmp) return -2;

    memset(tmp, 0, new_size);
    if (e->mf->data && e->mf->size > 0) {
        memcpy(tmp, e->mf->data, e->mf->size);
    }
    memcpy(tmp + e->offset, buf, count);

    int res = migfs_write(e->path, tmp, new_size);
    kfree(tmp);
    if (res != 0) return -3;

    e->mf = migfs_open(e->path);
    e->offset += (uint32_t)count;
    return (int)count;
}

int vfs_seek(int fd, int offset, int whence) {
    if (fd < 3 || fd >= VFS_MAX_FDS) return -1;
    vfs_fd_entry_t* e = &fd_table[fd];
    if (!e->in_use || !e->mf) return -1;

    int new_off = (int)e->offset;
    if (whence == VFS_SEEK_SET) new_off = offset;
    else if (whence == VFS_SEEK_CUR) new_off += offset;
    else if (whence == VFS_SEEK_END) new_off = (int)e->mf->size + offset;
    else return -1;

    if (new_off < 0) new_off = 0;
    if ((uint32_t)new_off > e->mf->size) new_off = (int)e->mf->size;
    e->offset = (uint32_t)new_off;
    return new_off;
}

int vfs_stat(const char* path, vfs_stat_t* out_stat) {
    if (!path || !out_stat) return -1;
    migfs_file_t* mf = migfs_open(path);
    if (!mf) return -1;

    out_stat->size = mf->size;
    out_stat->flags = mf->flags;
    out_stat->is_dir = (mf->flags & MIGFS_FILE_DIRECTORY) ? 1 : 0;
    out_stat->created_time = mf->created_time;
    out_stat->modified_time = mf->modified_time;
    return 0;
}
