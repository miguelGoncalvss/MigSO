#ifndef FS_VFS_H
#define FS_VFS_H

#include <libc/stdint.h>
#include <libc/stddef.h>

#define VFS_MAX_FDS     32
#define VFS_O_RDONLY    0x01
#define VFS_O_WRONLY    0x02
#define VFS_O_RDWR      0x03
#define VFS_O_CREAT     0x04
#define VFS_O_APPEND    0x08

#define VFS_SEEK_SET    0
#define VFS_SEEK_CUR    1
#define VFS_SEEK_END    2

typedef struct {
    uint32_t size;
    uint32_t flags;
    int      is_dir;
    uint32_t created_time;
    uint32_t modified_time;
} vfs_stat_t;

void vfs_init(void);
int  vfs_open(const char* path, uint32_t flags);
int  vfs_close(int fd);
int  vfs_read(int fd, void* buf, size_t count);
int  vfs_write(int fd, const void* buf, size_t count);
int  vfs_seek(int fd, int offset, int whence);
int  vfs_stat(const char* path, vfs_stat_t* out_stat);

#endif // FS_VFS_H
